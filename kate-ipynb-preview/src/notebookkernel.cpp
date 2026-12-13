/*
    SPDX-License-Identifier: LGPL-2.0-or-later
*/

#include "notebookkernel.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStandardPaths>

#ifdef Q_OS_UNIX
#include <csignal>
#endif

namespace KateNotebook
{

namespace
{

const char *kWorkerScript = R"PY(
import ast
import atexit
import base64
import contextlib
import io
import json
import os
import queue
import re
import subprocess
import sys
import traceback

_proto_out = sys.stdout
_proto_in = sys.stdin

def _send(obj):
    _proto_out.write(json.dumps(obj, ensure_ascii=False) + "\n")
    _proto_out.flush()

_USE_IPYKERNEL = False
_km = None
_kc = None

try:
    import jupyter_client
    import ipykernel  # noqa: F401
    _km = jupyter_client.KernelManager(
        kernel_cmd=[sys.executable, "-m", "ipykernel_launcher", "-f", "{connection_file}"]
    )
    _km.start_kernel()
    _kc = _km.client()
    _kc.start_channels()
    _kc.wait_for_ready(timeout=20)
    _USE_IPYKERNEL = True
except Exception:
    if _kc is not None:
        try:
            _kc.stop_channels()
        except Exception:
            pass
    if _km is not None:
        try:
            _km.shutdown_kernel(now=True)
        except Exception:
            pass
    _km = None
    _kc = None
    _USE_IPYKERNEL = False

def _cleanup_ipykernel():
    global _km, _kc
    if _kc is not None:
        try:
            _kc.stop_channels()
        except Exception:
            pass
        _kc = None
    if _km is not None:
        try:
            _km.shutdown_kernel(now=True)
        except Exception:
            pass
        _km = None

atexit.register(_cleanup_ipykernel)

_ns = {"__name__": "__main__"}
_exec_count = 0

def _extract_reprs(val):
    data = {}
    for method, mime in (
        ("_repr_png_", "image/png"),
        ("_repr_jpeg_", "image/jpeg"),
        ("_repr_svg_", "image/svg+xml"),
        ("_repr_html_", "text/html"),
        ("_repr_markdown_", "text/markdown"),
        ("_repr_latex_", "text/latex"),
    ):
        fn = getattr(val, method, None)
        if callable(fn):
            try:
                res = fn()
                if res is not None:
                    if isinstance(res, tuple):
                        res = res[0]
                    if isinstance(res, bytes):
                        res = base64.b64encode(res).decode("ascii")
                    data[mime] = res
            except Exception:
                pass
    try:
        data["text/plain"] = repr(val)
    except Exception:
        data["text/plain"] = "<unrepresentable>"
    return data

def _collect_matplotlib(outputs):
    plt = sys.modules.get("matplotlib.pyplot")
    if plt is None:
        return
    try:
        fignums = list(plt.get_fignums())
        for num in fignums:
            fig = plt.figure(num)
            buf = io.BytesIO()
            fig.savefig(buf, format="png", bbox_inches="tight", dpi=120)
            b64 = base64.b64encode(buf.getvalue()).decode("ascii")
            outputs.append({
                "output_type": "display_data",
                "data": {"image/png": b64},
                "metadata": {},
            })
        if fignums:
            plt.close("all")
    except Exception:
        pass

def _run_code_builtin(code, exec_count):
    outputs = []
    stdout_buf = io.StringIO()
    stderr_buf = io.StringIO()
    had_error = False

    stripped = code.lstrip()
    if stripped.startswith("%%bash\n") or stripped.startswith("%%sh\n"):
        body = stripped.split("\n", 1)[1] if "\n" in stripped else ""
        try:
            proc = subprocess.run(["bash", "-c", body], capture_output=True, text=True)
            if proc.stdout:
                outputs.append({"output_type": "stream", "name": "stdout", "text": proc.stdout})
            if proc.stderr:
                outputs.append({"output_type": "stream", "name": "stderr", "text": proc.stderr})
            if proc.returncode != 0:
                had_error = True
                outputs.append({
                    "output_type": "error",
                    "ename": "CalledProcessError",
                    "evalue": f"Exit status {proc.returncode}",
                    "traceback": [f"Command exited with status {proc.returncode}"],
                })
        except Exception as exc:
            had_error = True
            outputs.append({
                "output_type": "error",
                "ename": type(exc).__name__,
                "evalue": str(exc),
                "traceback": traceback.format_exc().splitlines(),
            })
        return outputs, had_error

    try:
        tree = ast.parse(code, filename=f"<cell-{exec_count}>", mode="exec")
    except SyntaxError as exc:
        return [{
            "output_type": "error",
            "ename": type(exc).__name__,
            "evalue": str(exc),
            "traceback": traceback.format_exc().splitlines(),
        }], True

    last_expr = None
    if tree.body and isinstance(tree.body[-1], ast.Expr):
        last_expr = ast.Expression(body=tree.body.pop().value)
        ast.fix_missing_locations(last_expr)

    result_val = None
    has_result = False
    with contextlib.redirect_stdout(stdout_buf), contextlib.redirect_stderr(stderr_buf):
        try:
            if tree.body:
                exec(compile(tree, f"<cell-{exec_count}>", "exec"), _ns, _ns)
            if last_expr is not None:
                result_val = eval(compile(last_expr, f"<cell-{exec_count}>", "eval"), _ns, _ns)
                has_result = result_val is not None
        except BaseException as exc:
            had_error = True
            tb_lines = traceback.format_exception(type(exc), exc, exc.__traceback__)
            outputs.append({
                "output_type": "error",
                "ename": type(exc).__name__,
                "evalue": str(exc),
                "traceback": [line.rstrip("\n") for line in tb_lines],
            })

    out_s = stdout_buf.getvalue()
    err_s = stderr_buf.getvalue()
    if out_s:
        outputs.insert(0, {"output_type": "stream", "name": "stdout", "text": out_s})
    if err_s:
        outputs.insert(1 if out_s else 0, {"output_type": "stream", "name": "stderr", "text": err_s})

    if has_result and not had_error:
        outputs.append({
            "output_type": "execute_result",
            "execution_count": exec_count,
            "data": _extract_reprs(result_val),
            "metadata": {},
        })

    _collect_matplotlib(outputs)
    return outputs, had_error

def _run_code_ipykernel(code):
    while True:
        try:
            _kc.get_iopub_msg(timeout=0)
        except queue.Empty:
            break

    msg_id = _kc.execute(code, store_history=True)
    outputs = []
    had_error = False
    exec_count = 0

    while True:
        try:
            msg = _kc.get_iopub_msg(timeout=0.4)
        except queue.Empty:
            continue
        except KeyboardInterrupt:
            try:
                _km.interrupt_kernel()
            except Exception:
                pass
            continue

        if msg.get("parent_header", {}).get("msg_id") != msg_id:
            continue

        mtype = msg.get("msg_type")
        content = msg.get("content", {})

        if mtype == "status" and content.get("execution_state") == "idle":
            break
        elif mtype == "stream":
            name = content.get("name", "stdout")
            text = content.get("text", "")
            if outputs and outputs[-1].get("output_type") == "stream" and outputs[-1].get("name") == name:
                outputs[-1]["text"] += text
            else:
                outputs.append({"output_type": "stream", "name": name, "text": text})
        elif mtype == "display_data":
            outputs.append({
                "output_type": "display_data",
                "data": content.get("data", {}),
                "metadata": content.get("metadata", {}),
            })
        elif mtype == "execute_result":
            ec = content.get("execution_count", 0)
            if ec:
                exec_count = ec
            outputs.append({
                "output_type": "execute_result",
                "execution_count": ec,
                "data": content.get("data", {}),
                "metadata": content.get("metadata", {}),
            })
        elif mtype == "error":
            had_error = True
            outputs.append({
                "output_type": "error",
                "ename": content.get("ename", "Error"),
                "evalue": content.get("evalue", ""),
                "traceback": content.get("traceback", []),
            })
        elif mtype == "clear_output":
            outputs.clear()

    while True:
        try:
            reply = _kc.get_shell_msg(timeout=2.0)
            if reply.get("parent_header", {}).get("msg_id") == msg_id:
                ec = reply.get("content", {}).get("execution_count")
                if isinstance(ec, int):
                    exec_count = ec
                break
        except queue.Empty:
            break

    return outputs, had_error, exec_count

def _complete_builtin(expr, all_code):
    import builtins
    import keyword

    matches = set()
    if "." in expr:
        base_str, prefix = expr.rsplit(".", 1)
        parts = base_str.split(".")
        obj = None
        if parts and parts[0].isidentifier():
            if parts[0] in _ns:
                obj = _ns[parts[0]]
            elif hasattr(builtins, parts[0]):
                obj = getattr(builtins, parts[0])
            for attr in parts[1:]:
                if obj is None or not attr.isidentifier():
                    obj = None
                    break
                try:
                    obj = getattr(obj, attr)
                except Exception:
                    obj = None
                    break
        if obj is not None:
            try:
                for name in dir(obj):
                    if name.startswith(prefix):
                        matches.add(name)
            except Exception:
                pass
        return sorted(matches, key=lambda n: (n.startswith("_"), n.lower()))[:80]

    prefix = expr
    for name in _ns.keys():
        if name.startswith(prefix) and not name.startswith("_"):
            matches.add(name)
    for name in dir(builtins):
        if name.startswith(prefix) and not name.startswith("_"):
            matches.add(name)
    for kw in keyword.kwlist:
        if kw.startswith(prefix):
            matches.add(kw)
    if all_code:
        for tok in re.findall(r"\b[A-Za-z_][A-Za-z0-9_]*\b", all_code):
            if tok.startswith(prefix) and tok != prefix:
                matches.add(tok)
    return sorted(matches, key=lambda n: (n.startswith("_"), n.lower()))[:80]

def _complete_ipykernel(expr, all_code):
    try:
        cid = _kc.complete(expr, len(expr))
        while True:
            reply = _kc.get_shell_msg(timeout=2.0)
            if reply.get("parent_header", {}).get("msg_id") == cid:
                c = reply.get("content", {})
                raw_matches = c.get("matches", [])
                cursor_start = c.get("cursor_start", 0)
                last_dot = expr.rfind(".")
                items = set()
                for m in raw_matches:
                    if last_dot >= 0 and cursor_start <= last_dot and "." in m:
                        m = m.rsplit(".", 1)[-1]
                    items.add(m)
                if "." not in expr and all_code:
                    for tok in re.findall(r"\b[A-Za-z_][A-Za-z0-9_]*\b", all_code):
                        if tok.startswith(expr) and tok != expr:
                            items.add(tok)
                return sorted(items, key=lambda n: (n.startswith("_"), n.lower()))[:80]
    except Exception:
        return _complete_builtin(expr, all_code)

def _format_python_builtin(code):
    import tokenize
    if not code.strip():
        return code
    lines = code.replace("\r\n", "\n").splitlines()
    code_norm = "\n".join(l.rstrip() for l in lines)
    if code.endswith("\n"):
        code_norm += "\n"
    try:
        ast.parse(code_norm)
    except SyntaxError:
        return code_norm

    fstring_start_tok = getattr(tokenize, "FSTRING_START", None)
    fstring_end_tok = getattr(tokenize, "FSTRING_END", None)
    raw_lines = code_norm.splitlines(keepends=True)

    def slice_src(start, end):
        sr, sc = start
        er, ec = end
        if sr == er:
            return raw_lines[sr - 1][sc:ec]
        parts = [raw_lines[sr - 1][sc:]]
        for r in range(sr + 1, er):
            parts.append(raw_lines[r - 1])
        parts.append(raw_lines[er - 1][:ec])
        return "".join(parts)

    tokens = list(tokenize.generate_tokens(io.StringIO(code_norm).readline))
    buf = []
    cur_row = 1
    cur_col = 0
    depth = 0
    prev_meaningful = None
    fstring_depth = 0
    fstring_start_pos = None

    BIN_OPS = {
        "+=", "-=", "*=", "/=", "//=", "%=", "**=", "&=", "|=", "^=", ">>=", "<<=", ":=",
        "==", "!=", "<=", ">=", "<", ">", "+", "-", "*", "/", "//", "%", "**", "&", "|", "^", "@"
    }

    for tok in tokens:
        ttype, tstr, (srow, scol), (erow, ecol), _ = tok
        if ttype in (tokenize.ENCODING, tokenize.ENDMARKER):
            continue

        if fstring_start_tok is not None and ttype == fstring_start_tok:
            if fstring_depth == 0:
                if srow > cur_row:
                    buf.append("\n" * (srow - cur_row))
                    cur_row = srow
                    cur_col = 0
                    prev_meaningful = None
                if prev_meaningful is None:
                    buf.append(" " * scol)
                elif prev_meaningful[1] not in ("(", "[", "{", ".") and prev_meaningful[1] != ",":
                    if prev_meaningful[1] in BIN_OPS or prev_meaningful[1] in ("=", ":", "->") or prev_meaningful[0] == tokenize.NAME:
                        if prev_meaningful[1] != "=" or depth == 0:
                            buf.append(" ")
                elif prev_meaningful[1] == ",":
                    buf.append(" ")
                fstring_start_pos = (srow, scol)
            fstring_depth += 1
            continue

        if fstring_depth > 0:
            if fstring_end_tok is not None and ttype == fstring_end_tok:
                fstring_depth -= 1
                if fstring_depth == 0:
                    raw_fstr = slice_src(fstring_start_pos, (erow, ecol))
                    buf.append(raw_fstr)
                    cur_row = erow
                    cur_col = ecol
                    prev_meaningful = (tokenize.STRING, raw_fstr, fstring_start_pos[0], fstring_start_pos[1])
            continue

        if ttype in (tokenize.NL, tokenize.NEWLINE):
            buf.append("\n")
            cur_row += 1
            cur_col = 0
            prev_meaningful = None
            continue
        if ttype in (tokenize.INDENT, tokenize.DEDENT):
            continue

        if srow > cur_row:
            buf.append("\n" * (srow - cur_row))
            cur_row = srow
            cur_col = 0
            prev_meaningful = None

        if prev_meaningful is None:
            buf.append(" " * scol)
        else:
            ptype, pstr, _, _ = prev_meaningful
            need_space = False
            no_space = False

            if pstr in ("(", "[", "{", ".", "@") or tstr in (")", "]", "}", ",", ".", ";"):
                no_space = True
            elif tstr in ("(", "[") and pstr not in ("return", "yield", "if", "elif", "while", "assert", "not", "and", "or", "in", "is", "=", "->", ":", ",") and pstr not in BIN_OPS:
                no_space = True
            elif ttype == tokenize.COMMENT:
                spaces = max(2, scol - cur_col)
                buf.append(" " * spaces)
                no_space = True
            elif tstr == ":":
                no_space = True
            elif pstr == ":":
                need_space = not (depth > 0 and ptype == tokenize.OP and tstr in ("]", ","))
                if depth > 0 and (ttype == tokenize.NUMBER or pstr == ":"):
                    need_space = (scol > cur_col) or (ttype != tokenize.NUMBER)
                if depth > 0 and prev_meaningful is not None:
                    need_space = (scol > cur_col) if tstr in ("-", "1", "0") else True
            elif tstr == "->" or pstr == "->":
                need_space = True
            elif pstr == ",":
                need_space = True
            elif tstr == "=" or pstr == "=":
                if depth > 0 and (tstr == "=" and ptype == tokenize.NAME or pstr == "="):
                    no_space = True
                else:
                    need_space = True
            elif tstr in BIN_OPS or pstr in BIN_OPS:
                if tstr in ("+", "-", "*", "**") and ptype == tokenize.OP and pstr in ("(", "[", "{", ",", ":", "=", "->", "return", "yield") or (pstr in ("+", "-") and ttype in (tokenize.NUMBER, tokenize.NAME) and scol == cur_col):
                    no_space = True
                else:
                    need_space = True
            elif ptype in (tokenize.NAME, tokenize.NUMBER, tokenize.STRING) and ttype in (tokenize.NAME, tokenize.NUMBER, tokenize.STRING):
                need_space = True

            if not no_space and need_space:
                buf.append(" ")
            elif not no_space and not need_space:
                if scol > cur_col:
                    buf.append(" ")

        buf.append(tstr)
        cur_row = erow
        cur_col = ecol
        if ttype != tokenize.COMMENT:
            prev_meaningful = (ttype, tstr, srow, scol)
            if tstr in ("(", "[", "{"):
                depth += 1
            elif tstr in (")", "]", "}") and depth > 0:
                depth -= 1

    out = "".join(buf)
    final_lines = []
    blank_run = 0
    for ln in out.splitlines():
        if not ln.strip():
            blank_run += 1
            if blank_run <= 2:
                final_lines.append("")
        else:
            blank_run = 0
            final_lines.append(ln.rstrip())
    res = "\n".join(final_lines)
    if code.endswith("\n") and not res.endswith("\n"):
        res += "\n"
    try:
        ast.parse(res)
        return res
    except SyntaxError:
        return code_norm

def _format_python(code):
    import shutil
    env_bin = os.path.dirname(sys.executable)
    for cmd_name, args in (
        ("ruff", ["format", "--stdin-filename", "cell.py", "-"]),
        ("black", ["-q", "-"]),
        ("autopep8", ["-"]),
    ):
        exe = os.path.join(env_bin, cmd_name)
        if not os.path.isfile(exe):
            exe = shutil.which(cmd_name) or ""
        if exe:
            try:
                p = subprocess.run([exe] + args, input=code, capture_output=True, text=True, timeout=5)
                if p.returncode == 0 and p.stdout:
                    return p.stdout.rstrip("\n") if not code.endswith("\n") else p.stdout
            except Exception:
                pass
    res = _format_python_builtin(code)
    return res.rstrip("\n") if not code.endswith("\n") else res

_send({
    "type": "ready",
    "python": ".".join(map(str, sys.version_info[:3])),
    "backend": "ipykernel" if _USE_IPYKERNEL else "builtin",
})

while True:
    try:
        line = _proto_in.readline()
    except KeyboardInterrupt:
        continue
    if not line:
        break
    line = line.strip()
    if not line:
        continue
    try:
        req = json.loads(line)
    except Exception:
        continue
    rtype = req.get("type")
    if rtype == "shutdown":
        break
    if rtype == "complete":
        req_id = req.get("id")
        expr = req.get("expr", "")
        all_code = req.get("all_code", "")
        items = _complete_ipykernel(expr, all_code) if _USE_IPYKERNEL else _complete_builtin(expr, all_code)
        _send({"type": "completions", "id": req_id, "items": items})
        continue
    if rtype == "format":
        req_id = req.get("id")
        cell_idx = req.get("cell", -1)
        code = req.get("code", "")
        _send({"type": "formatted", "id": req_id, "cell": cell_idx, "code": _format_python(code)})
        continue
    if rtype == "execute":
        req_id = req.get("id")
        code = req.get("code", "")
        if _USE_IPYKERNEL:
            outputs, had_error, ec = _run_code_ipykernel(code)
            _exec_count = ec or (_exec_count + 1)
        else:
            _exec_count += 1
            try:
                outputs, had_error = _run_code_builtin(code, _exec_count)
            except KeyboardInterrupt:
                outputs = [{
                    "output_type": "error",
                    "ename": "KeyboardInterrupt",
                    "evalue": "Execution interrupted",
                    "traceback": ["KeyboardInterrupt: Execution interrupted by user"],
                }]
                had_error = True
        _send({
            "type": "result",
            "id": req_id,
            "execution_count": _exec_count,
            "outputs": outputs,
            "had_error": had_error,
        })

_cleanup_ipykernel()
)PY";

} // namespace

NotebookKernel::NotebookKernel(QObject *parent)
    : QObject(parent)
{
    m_pythonExecutable = detectPython(QString());
}

NotebookKernel::~NotebookKernel()
{
    shutdown();
}

QString NotebookKernel::detectPython(const QString &workingDir)
{
    if (!workingDir.isEmpty()) {
        const QDir dir(workingDir);
        const QStringList candidates = {
            dir.filePath(QStringLiteral(".venv/bin/python")),
            dir.filePath(QStringLiteral("venv/bin/python")),
            dir.filePath(QStringLiteral("../.venv/bin/python")),
            dir.filePath(QStringLiteral("../venv/bin/python")),
        };
        for (const QString &cand : candidates) {
            const QFileInfo fi(cand);
            if (fi.exists() && fi.isExecutable()) {
                return QDir::cleanPath(fi.absoluteFilePath());
            }
        }
    }

    QString sysPy = QStandardPaths::findExecutable(QStringLiteral("python3"));
    if (sysPy.isEmpty()) {
        sysPy = QStandardPaths::findExecutable(QStringLiteral("python"));
    }
    return sysPy;
}

void NotebookKernel::setPythonExecutable(const QString &pythonPath)
{
    if (m_pythonExecutable == pythonPath) {
        return;
    }
    m_pythonExecutable = pythonPath;
    if (isRunning()) {
        restart();
    }
}

void NotebookKernel::setWorkingDirectory(const QString &dir)
{
    if (m_workingDir == dir) {
        return;
    }
    m_workingDir = dir;
    if (m_pythonExecutable.isEmpty() || !QFileInfo::exists(m_pythonExecutable)) {
        m_pythonExecutable = detectPython(m_workingDir);
    }
}

bool NotebookKernel::isRunning() const
{
    return m_process && m_process->state() != QProcess::NotRunning;
}

void NotebookKernel::ensureStarted()
{
    if (isRunning()) {
        return;
    }

    if (m_pythonExecutable.isEmpty()) {
        m_pythonExecutable = detectPython(m_workingDir);
    }
    if (m_pythonExecutable.isEmpty()) {
        Q_EMIT kernelError(QStringLiteral("No Python 3 interpreter found in PATH."));
        return;
    }

    if (m_process) {
        m_process->deleteLater();
        m_process = nullptr;
    }

    m_ready = false;
    m_busy = false;
    m_stdoutBuffer.clear();

    m_process = new QProcess(this);
    if (!m_workingDir.isEmpty() && QDir(m_workingDir).exists()) {
        m_process->setWorkingDirectory(m_workingDir);
    }
    m_process->setProcessChannelMode(QProcess::SeparateChannels);

    connect(m_process, &QProcess::readyReadStandardOutput, this, &NotebookKernel::onReadyReadStdout);
    connect(m_process, &QProcess::finished, this, &NotebookKernel::onProcessFinished);
    connect(m_process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError) {
        if (m_process) {
            Q_EMIT kernelError(m_process->errorString());
        }
    });

    m_process->start(m_pythonExecutable, {QStringLiteral("-u"), QStringLiteral("-c"), QString::fromUtf8(kWorkerScript)});
    Q_EMIT kernelStateChanged(true, false, QStringLiteral("Starting Python..."));
}

void NotebookKernel::warmUp()
{
    ensureStarted();
}

void NotebookKernel::enqueueCell(int cellIndex, const QString &code)
{
    m_queue.enqueue({cellIndex, code});
    ensureStarted();
    dispatchNext();
}

void NotebookKernel::requestCompletions(int cellIndex, const QString &expr, const QString &allCode)
{
    if (!m_ready || m_busy || !isRunning()) {
        return;
    }
    const int reqId = m_nextRequestId++;
    m_activeCompleteCell = cellIndex;
    m_activeCompleteExpr = expr;

    QJsonObject req;
    req.insert(QStringLiteral("type"), QStringLiteral("complete"));
    req.insert(QStringLiteral("id"), reqId);
    req.insert(QStringLiteral("expr"), expr);
    req.insert(QStringLiteral("all_code"), allCode);

    m_process->write(QJsonDocument(req).toJson(QJsonDocument::Compact) + '\n');
}

void NotebookKernel::requestFormat(int cellIndex, const QString &code)
{
    ensureStarted();
    if (!m_ready || !isRunning()) {
        return;
    }
    const int reqId = m_nextRequestId++;
    QJsonObject req;
    req.insert(QStringLiteral("type"), QStringLiteral("format"));
    req.insert(QStringLiteral("id"), reqId);
    req.insert(QStringLiteral("cell"), cellIndex);
    req.insert(QStringLiteral("code"), code);
    m_process->write(QJsonDocument(req).toJson(QJsonDocument::Compact) + '\n');
}

void NotebookKernel::dispatchNext()
{
    if (!m_ready || m_busy || m_queue.isEmpty() || !isRunning()) {
        return;
    }

    m_activeTask = m_queue.dequeue();
    m_activeRequestId = m_nextRequestId++;
    m_busy = true;

    QJsonObject req;
    req.insert(QStringLiteral("type"), QStringLiteral("execute"));
    req.insert(QStringLiteral("id"), m_activeRequestId);
    req.insert(QStringLiteral("code"), m_activeTask.code);

    const QByteArray payload = QJsonDocument(req).toJson(QJsonDocument::Compact) + '\n';
    m_process->write(payload);

    Q_EMIT kernelStateChanged(true, true, QStringLiteral("Python %1 · %2 (busy)").arg(m_pythonVersion, m_backendName));
    Q_EMIT cellStarted(m_activeTask.cellIndex);
}

void NotebookKernel::onReadyReadStdout()
{
    if (!m_process) {
        return;
    }
    m_stdoutBuffer.append(m_process->readAllStandardOutput());

    while (true) {
        const int nl = m_stdoutBuffer.indexOf('\n');
        if (nl < 0) {
            break;
        }
        const QByteArray line = m_stdoutBuffer.left(nl).trimmed();
        m_stdoutBuffer.remove(0, nl + 1);
        if (line.isEmpty()) {
            continue;
        }

        const QJsonDocument doc = QJsonDocument::fromJson(line);
        if (!doc.isObject()) {
            continue;
        }
        const QJsonObject obj = doc.object();
        const QString type = obj.value(QStringLiteral("type")).toString();

        if (type == QStringLiteral("ready")) {
            m_ready = true;
            m_pythonVersion = obj.value(QStringLiteral("python")).toString();
            m_backendName = obj.value(QStringLiteral("backend")).toString(QStringLiteral("builtin"));
            Q_EMIT kernelStateChanged(true, false, QStringLiteral("Python %1 · %2 (ready)").arg(m_pythonVersion, m_backendName));
            dispatchNext();
        } else if (type == QStringLiteral("completions")) {
            QStringList items;
            const QJsonArray arr = obj.value(QStringLiteral("items")).toArray();
            items.reserve(arr.size());
            for (const QJsonValue &v : arr) {
                items.append(v.toString());
            }
            Q_EMIT completionsReady(m_activeCompleteCell, m_activeCompleteExpr, items);
        } else if (type == QStringLiteral("formatted")) {
            const int cellIdx = obj.value(QStringLiteral("cell")).toInt(-1);
            const QString formattedCode = obj.value(QStringLiteral("code")).toString();
            Q_EMIT formatReady(cellIdx, formattedCode);
        } else if (type == QStringLiteral("result")) {
            const int id = obj.value(QStringLiteral("id")).toInt(-1);
            if (id != m_activeRequestId) {
                continue;
            }
            const int execCount = obj.value(QStringLiteral("execution_count")).toInt();
            const QJsonArray outputs = obj.value(QStringLiteral("outputs")).toArray();
            const bool hadError = obj.value(QStringLiteral("had_error")).toBool();
            const int cellIdx = m_activeTask.cellIndex;

            m_busy = false;
            m_activeRequestId = -1;
            if (hadError) {
                m_queue.clear();
            }

            Q_EMIT kernelStateChanged(true, false, QStringLiteral("Python %1 · %2 (ready)").arg(m_pythonVersion, m_backendName));
            Q_EMIT cellFinished(cellIdx, execCount, outputs, hadError);
            dispatchNext();
        }
    }
}

void NotebookKernel::onProcessFinished(int, QProcess::ExitStatus)
{
    const bool wasBusy = m_busy;
    const int failedCell = m_activeTask.cellIndex;

    m_ready = false;
    m_busy = false;
    m_activeRequestId = -1;
    m_queue.clear();

    if (wasBusy && failedCell >= 0) {
        const QString errOut = m_process ? QString::fromUtf8(m_process->readAllStandardError()).trimmed() : QString();
        QJsonObject errObj;
        errObj.insert(QStringLiteral("output_type"), QStringLiteral("error"));
        errObj.insert(QStringLiteral("ename"), QStringLiteral("KernelExited"));
        errObj.insert(QStringLiteral("evalue"), errOut.isEmpty() ? QStringLiteral("Python kernel terminated") : errOut);
        errObj.insert(QStringLiteral("traceback"), QJsonArray{errObj.value(QStringLiteral("evalue"))});
        Q_EMIT cellFinished(failedCell, 0, QJsonArray{errObj}, true);
    }

    Q_EMIT kernelStateChanged(false, false, QStringLiteral("Kernel stopped"));
}

void NotebookKernel::interrupt()
{
    m_queue.clear();
    if (!isRunning()) {
        return;
    }
#ifdef Q_OS_UNIX
    const qint64 pid = m_process->processId();
    if (pid > 0) {
        ::kill(static_cast<pid_t>(pid), SIGINT);
    }
#endif
}

void NotebookKernel::restart()
{
    shutdown();
    ensureStarted();
}

void NotebookKernel::shutdown()
{
    m_queue.clear();
    m_ready = false;
    m_busy = false;
    m_activeRequestId = -1;
    if (!m_process) {
        return;
    }
    if (m_process->state() != QProcess::NotRunning) {
        m_process->write("{\"type\":\"shutdown\"}\n");
        m_process->closeWriteChannel();
        if (!m_process->waitForFinished(400)) {
            m_process->kill();
            m_process->waitForFinished(400);
        }
    }
    m_process->deleteLater();
    m_process = nullptr;
    Q_EMIT kernelStateChanged(false, false, QStringLiteral("Kernel stopped"));
}

} // namespace KateNotebook
