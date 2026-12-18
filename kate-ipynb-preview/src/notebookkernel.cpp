/*
    SPDX-License-Identifier: LGPL-2.0-or-later
*/

#include "notebookkernel.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>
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
import builtins
import contextlib
import getpass
import io
import json
import os
import queue
import re
import subprocess
import sys
import time
import traceback
import types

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

def _read_input_reply(req_id, prompt, password):
    _send({
        "type": "input_request",
        "id": req_id,
        "prompt": str(prompt or ""),
        "password": bool(password),
    })
    while True:
        line = _proto_in.readline()
        if not line:
            raise EOFError("Kernel stdin closed")
        line = line.strip()
        if not line:
            continue
        try:
            msg = json.loads(line)
        except Exception:
            continue
        mtype = msg.get("type")
        if mtype == "input_reply":
            return str(msg.get("value", ""))
        if mtype == "shutdown":
            raise KeyboardInterrupt("Shutdown requested")

class _LiveStream(io.TextIOBase):
    def __init__(self, stream_name, outputs, req_id, flush_cb):
        self._name = stream_name
        self._outputs = outputs
        self._req_id = req_id
        self._flush_cb = flush_cb

    def write(self, s):
        if not s:
            return 0
        if self._outputs and self._outputs[-1].get("output_type") == "stream" and self._outputs[-1].get("name") == self._name:
            self._outputs[-1]["text"] += s
        else:
            self._outputs.append({"output_type": "stream", "name": self._name, "text": s})
        self._flush_cb(False)
        return len(s)

    def flush(self):
        self._flush_cb(True)

def _run_code_builtin(code, exec_count, req_id):
    outputs = []
    had_error = False
    last_emit = [0.0]

    def emit_update(force=False):
        now = time.monotonic()
        if force or (now - last_emit[0]) >= 0.04:
            last_emit[0] = now
            _send({"type": "output_update", "id": req_id, "outputs": outputs})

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
    stdout_stream = _LiveStream("stdout", outputs, req_id, emit_update)
    stderr_stream = _LiveStream("stderr", outputs, req_id, emit_update)

    orig_input = builtins.input
    orig_getpass = getpass.getpass

    def _custom_input(prompt=""):
        emit_update(True)
        return _read_input_reply(req_id, prompt, False)

    def _custom_getpass(prompt="Password: ", stream=None):
        emit_update(True)
        return _read_input_reply(req_id, prompt, True)

    builtins.input = _custom_input
    getpass.getpass = _custom_getpass
    try:
        with contextlib.redirect_stdout(stdout_stream), contextlib.redirect_stderr(stderr_stream):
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
    finally:
        builtins.input = orig_input
        getpass.getpass = orig_getpass

    if has_result and not had_error:
        outputs.append({
            "output_type": "execute_result",
            "execution_count": exec_count,
            "data": _extract_reprs(result_val),
            "metadata": {},
        })

    _collect_matplotlib(outputs)
    return outputs, had_error

def _run_code_ipykernel(code, req_id):
    while True:
        try:
            _kc.get_iopub_msg(timeout=0)
        except queue.Empty:
            break
    while True:
        try:
            _kc.get_stdin_msg(timeout=0)
        except queue.Empty:
            break

    msg_id = _kc.execute(code, store_history=True, allow_stdin=True)
    outputs = []
    had_error = False
    exec_count = 0
    last_emit = 0.0
    dirty = False

    def maybe_emit(force=False):
        nonlocal last_emit, dirty
        if not dirty and not force:
            return
        now = time.monotonic()
        if force or (now - last_emit) >= 0.04:
            last_emit = now
            dirty = False
            _send({"type": "output_update", "id": req_id, "outputs": outputs})

    while True:
        try:
            stdin_msg = _kc.get_stdin_msg(timeout=0)
            if stdin_msg.get("parent_header", {}).get("msg_id") == msg_id and stdin_msg.get("msg_type") == "input_request":
                maybe_emit(True)
                sc = stdin_msg.get("content", {})
                try:
                    reply_val = _read_input_reply(req_id, sc.get("prompt", ""), sc.get("password", False))
                    _kc.input(reply_val)
                except KeyboardInterrupt:
                    try:
                        _km.interrupt_kernel()
                    except Exception:
                        pass
                except Exception:
                    try:
                        _kc.input("")
                    except Exception:
                        pass
        except queue.Empty:
            pass
        except KeyboardInterrupt:
            try:
                _km.interrupt_kernel()
            except Exception:
                pass

        try:
            msg = _kc.get_iopub_msg(timeout=0.05)
        except queue.Empty:
            maybe_emit(False)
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
            dirty = True
            maybe_emit(False)
        elif mtype == "display_data":
            outputs.append({
                "output_type": "display_data",
                "data": content.get("data", {}),
                "metadata": content.get("metadata", {}),
            })
            dirty = True
            maybe_emit(True)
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
            dirty = True
            maybe_emit(True)
        elif mtype == "error":
            had_error = True
            outputs.append({
                "output_type": "error",
                "ename": content.get("ename", "Error"),
                "evalue": content.get("evalue", ""),
                "traceback": content.get("traceback", []),
            })
            dirty = True
            maybe_emit(True)
        elif mtype == "clear_output":
            outputs.clear()
            dirty = True
            maybe_emit(True)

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

def _summarize_namespace(ns_dict):
    rows = []
    for name, val in sorted(ns_dict.items()):
        if name.startswith("_"):
            continue
        if isinstance(val, (types.ModuleType, types.FunctionType, types.BuiltinFunctionType, type)):
            continue
        tname = type(val).__name__
        size_str = ""
        shape = getattr(val, "shape", None)
        if shape is not None:
            dtype = getattr(val, "dtype", None)
            size_str = str(shape) + (f" ({dtype})" if dtype is not None else "")
        elif isinstance(val, (list, tuple, dict, set, frozenset, bytes, bytearray, str)):
            size_str = f"len={len(val)}"
        try:
            preview = repr(val).replace("\n", " ")
            if len(preview) > 120:
                preview = preview[:117] + "..."
        except Exception:
            preview = "<unrepresentable>"
        rows.append({
            "name": name,
            "type": tname,
            "size": size_str,
            "preview": preview,
        })
        if len(rows) >= 120:
            break
    return rows

def _inspect_vars_ipykernel():
    expr = (
        "__import__('json').dumps(["
        "{'name': k, 'type': type(v).__name__, "
        "'size': (str(v.shape) + (f' ({v.dtype})' if hasattr(v, 'dtype') else '')) if hasattr(v, 'shape') "
        "else (f'len={len(v)}' if isinstance(v, (list, tuple, dict, set, frozenset, bytes, bytearray, str)) else ''), "
        "'preview': (repr(v).replace('\\n', ' ')[:117] + '...') if len(repr(v).replace('\\n', ' ')) > 120 else repr(v).replace('\\n', ' ')} "
        "for k, v in sorted(globals().items()) "
        "if not k.startswith('_') and k not in ('In', 'Out', 'get_ipython', 'exit', 'quit', 'open') "
        "and not isinstance(v, (__import__('types').ModuleType, __import__('types').FunctionType, __import__('types').BuiltinFunctionType, type))"
        "][:120])"
    )
    try:
        mid = _kc.execute("", silent=True, store_history=False, user_expressions={"v": expr})
        while True:
            reply = _kc.get_shell_msg(timeout=2.0)
            if reply.get("parent_header", {}).get("msg_id") == mid:
                uexpr = reply.get("content", {}).get("user_expressions", {}).get("v", {})
                raw = uexpr.get("data", {}).get("text/plain", "")
                if raw:
                    try:
                        parsed = ast.literal_eval(raw)
                        if isinstance(parsed, str):
                            return json.loads(parsed)
                    except Exception:
                        pass
                break
    except Exception:
        pass
    return []

def _complete_builtin(expr, all_code):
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
        code = req.get("code", "")
        _send({"type": "formatted", "id": req_id, "code": _format_python(code)})
        continue
    if rtype == "vars":
        rows = _inspect_vars_ipykernel() if _USE_IPYKERNEL else _summarize_namespace(_ns)
        _send({"type": "vars", "items": rows})
        continue
    if rtype == "execute":
        req_id = req.get("id")
        code = req.get("code", "")
        if _USE_IPYKERNEL:
            outputs, had_error, ec = _run_code_ipykernel(code, req_id)
            _exec_count = ec or (_exec_count + 1)
        else:
            _exec_count += 1
            try:
                outputs, had_error = _run_code_builtin(code, _exec_count, req_id)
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

QList<PythonEnvironment> NotebookKernel::discoverEnvironments(const QString &workingDir)
{
    QList<PythonEnvironment> envs;
    QSet<QString> seenPaths;

    auto addEnv = [&envs, &seenPaths](const QString &rawPath, const QString &label, const QString &source) {
        const QFileInfo fi(rawPath);
        if (!fi.exists() || !fi.isExecutable() || fi.isDir()) {
            return;
        }
        const QString absPath = QDir::cleanPath(fi.absoluteFilePath());
        const QString canon = fi.canonicalFilePath().isEmpty() ? absPath : fi.canonicalFilePath();
        if (seenPaths.contains(absPath) || seenPaths.contains(canon)) {
            return;
        }
        seenPaths.insert(absPath);
        seenPaths.insert(canon);
        envs.append({label, absPath, source});
    };

    // 1. Walk up from workingDir looking for virtualenvs (.venv, venv, env, .env)
    if (!workingDir.isEmpty()) {
        QDir dir(workingDir);
        for (int depth = 0; depth < 5 && dir.exists(); ++depth) {
            const QString dirName = dir.dirName().isEmpty() ? dir.absolutePath() : dir.dirName();
            for (const QString &vname : {QStringLiteral(".venv"), QStringLiteral("venv"), QStringLiteral("env"), QStringLiteral(".conda")}) {
                const QString cand = dir.filePath(vname + QStringLiteral("/bin/python"));
                if (QFileInfo::exists(cand)) {
                    addEnv(cand, QStringLiteral("%1 (%2)").arg(vname, dirName), QStringLiteral("venv"));
                }
            }
            if (QFileInfo::exists(dir.filePath(QStringLiteral(".git")))) {
                break;
            }
            if (!dir.cdUp()) {
                break;
            }
        }
    }

    // 2. Jupyter kernelspecs (~/.local/share/jupyter/kernels, /usr/local/..., /usr/share/...)
    const QString home = QDir::homePath();
    const QStringList kernelDirs = {
        home + QStringLiteral("/.local/share/jupyter/kernels"),
        QStringLiteral("/usr/local/share/jupyter/kernels"),
        QStringLiteral("/usr/share/jupyter/kernels"),
    };
    for (const QString &kdir : kernelDirs) {
        const QDir d(kdir);
        if (!d.exists()) {
            continue;
        }
        for (const QFileInfo &entry : d.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot)) {
            QFile kf(entry.absoluteFilePath() + QStringLiteral("/kernel.json"));
            if (!kf.open(QIODevice::ReadOnly)) {
                continue;
            }
            const QJsonObject kobj = QJsonDocument::fromJson(kf.readAll()).object();
            const QJsonArray argv = kobj.value(QStringLiteral("argv")).toArray();
            if (argv.isEmpty()) {
                continue;
            }
            QString exe = argv.at(0).toString();
            if (!exe.contains(QLatin1Char('/'))) {
                exe = QStandardPaths::findExecutable(exe);
            }
            if (exe.isEmpty()) {
                continue;
            }
            const QString display = kobj.value(QStringLiteral("display_name")).toString(entry.fileName());
            addEnv(exe, QStringLiteral("%1 [Jupyter]").arg(display), QStringLiteral("jupyter"));
        }
    }

    // 3. Conda / Mamba / Miniforge / Pyenv environments
    const QStringList condaRoots = {
        home + QStringLiteral("/miniforge3"),
        home + QStringLiteral("/mambaforge"),
        home + QStringLiteral("/miniconda3"),
        home + QStringLiteral("/anaconda3"),
        home + QStringLiteral("/.conda"),
    };
    for (const QString &root : condaRoots) {
        addEnv(root + QStringLiteral("/bin/python"),
               QStringLiteral("conda: base (%1)").arg(QFileInfo(root).fileName()),
               QStringLiteral("conda"));
        const QDir envDir(root + QStringLiteral("/envs"));
        if (envDir.exists()) {
            for (const QFileInfo &e : envDir.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot)) {
                addEnv(e.absoluteFilePath() + QStringLiteral("/bin/python"),
                       QStringLiteral("conda: %1").arg(e.fileName()),
                       QStringLiteral("conda"));
            }
        }
    }

    const QDir pyenvDir(home + QStringLiteral("/.pyenv/versions"));
    if (pyenvDir.exists()) {
        for (const QFileInfo &e : pyenvDir.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot)) {
            addEnv(e.absoluteFilePath() + QStringLiteral("/bin/python"),
                   QStringLiteral("pyenv: %1").arg(e.fileName()),
                   QStringLiteral("pyenv"));
        }
    }

    // 4. System python3 / python
    const QString sysPy3 = QStandardPaths::findExecutable(QStringLiteral("python3"));
    if (!sysPy3.isEmpty()) {
        addEnv(sysPy3, QStringLiteral("System python3"), QStringLiteral("system"));
    }
    const QString sysPy = QStandardPaths::findExecutable(QStringLiteral("python"));
    if (!sysPy.isEmpty()) {
        addEnv(sysPy, QStringLiteral("System python"), QStringLiteral("system"));
    }

    return envs;
}

QString NotebookKernel::detectPython(const QString &workingDir)
{
    if (!workingDir.isEmpty()) {
        QDir dir(workingDir);
        for (int depth = 0; depth < 5 && dir.exists(); ++depth) {
            for (const QString &vname : {QStringLiteral(".venv"), QStringLiteral("venv")}) {
                const QFileInfo fi(dir.filePath(vname + QStringLiteral("/bin/python")));
                if (fi.exists() && fi.isExecutable()) {
                    return QDir::cleanPath(fi.absoluteFilePath());
                }
            }
            if (QFileInfo::exists(dir.filePath(QStringLiteral(".git")))) {
                break;
            }
            if (!dir.cdUp()) {
                break;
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
    m_waitingForInput = false;
    m_stdoutBuffer.clear();
    m_pendingCompletions.clear();
    m_pendingFormats.clear();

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
    m_queue.enqueue({cellIndex, QString(), code});
    ensureStarted();
    dispatchNext();
}

void NotebookKernel::enqueueCellById(const QString &cellId, const QString &code)
{
    m_queue.enqueue({-1, cellId, code});
    ensureStarted();
    dispatchNext();
}

void NotebookKernel::requestCompletions(int cellIndex, const QString &expr, const QString &allCode)
{
    if (!m_ready || m_busy || !isRunning()) {
        return;
    }
    const int reqId = m_nextRequestId++;
    m_pendingCompletions.insert(reqId, {cellIndex, QString(), expr});

    QJsonObject req;
    req.insert(QStringLiteral("type"), QStringLiteral("complete"));
    req.insert(QStringLiteral("id"), reqId);
    req.insert(QStringLiteral("expr"), expr);
    req.insert(QStringLiteral("all_code"), allCode);

    m_process->write(QJsonDocument(req).toJson(QJsonDocument::Compact) + '\n');
}

void NotebookKernel::requestCompletionsById(const QString &cellId, const QString &expr, const QString &allCode)
{
    if (!m_ready || m_busy || !isRunning()) {
        return;
    }
    const int reqId = m_nextRequestId++;
    m_pendingCompletions.insert(reqId, {-1, cellId, expr});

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
    m_pendingFormats.insert(reqId, {cellIndex, QString()});
    QJsonObject req;
    req.insert(QStringLiteral("type"), QStringLiteral("format"));
    req.insert(QStringLiteral("id"), reqId);
    req.insert(QStringLiteral("code"), code);
    m_process->write(QJsonDocument(req).toJson(QJsonDocument::Compact) + '\n');
}

void NotebookKernel::requestFormatById(const QString &cellId, const QString &code)
{
    ensureStarted();
    if (!m_ready || !isRunning()) {
        return;
    }
    const int reqId = m_nextRequestId++;
    m_pendingFormats.insert(reqId, {-1, cellId});
    QJsonObject req;
    req.insert(QStringLiteral("type"), QStringLiteral("format"));
    req.insert(QStringLiteral("id"), reqId);
    req.insert(QStringLiteral("code"), code);
    m_process->write(QJsonDocument(req).toJson(QJsonDocument::Compact) + '\n');
}

void NotebookKernel::requestVariables()
{
    if (!m_ready || m_busy || !isRunning()) {
        return;
    }
    QJsonObject req;
    req.insert(QStringLiteral("type"), QStringLiteral("vars"));
    m_process->write(QJsonDocument(req).toJson(QJsonDocument::Compact) + '\n');
}

void NotebookKernel::sendInputReply(const QString &value)
{
    if (!isRunning()) {
        return;
    }
    m_waitingForInput = false;
    QJsonObject req;
    req.insert(QStringLiteral("type"), QStringLiteral("input_reply"));
    req.insert(QStringLiteral("value"), value);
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
    m_waitingForInput = false;

    QJsonObject req;
    req.insert(QStringLiteral("type"), QStringLiteral("execute"));
    req.insert(QStringLiteral("id"), m_activeRequestId);
    req.insert(QStringLiteral("code"), m_activeTask.code);

    const QByteArray payload = QJsonDocument(req).toJson(QJsonDocument::Compact) + '\n';
    m_process->write(payload);

    Q_EMIT kernelStateChanged(true, true, QStringLiteral("Python %1 · %2 (busy)").arg(m_pythonVersion, m_backendName));
    if (!m_activeTask.cellId.isEmpty()) {
        Q_EMIT cellStartedById(m_activeTask.cellId);
    }
    if (m_activeTask.cellIndex >= 0) {
        Q_EMIT cellStarted(m_activeTask.cellIndex);
    }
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
            const int reqId = obj.value(QStringLiteral("id")).toInt(-1);
            if (!m_pendingCompletions.contains(reqId)) {
                continue;
            }
            const PendingCompletion pending = m_pendingCompletions.take(reqId);
            QStringList items;
            const QJsonArray arr = obj.value(QStringLiteral("items")).toArray();
            items.reserve(arr.size());
            for (const QJsonValue &v : arr) {
                items.append(v.toString());
            }
            if (!pending.cellId.isEmpty()) {
                Q_EMIT completionsReadyById(pending.cellId, pending.expr, items);
            }
            if (pending.cellIndex >= 0) {
                Q_EMIT completionsReady(pending.cellIndex, pending.expr, items);
            }
        } else if (type == QStringLiteral("formatted")) {
            const int reqId = obj.value(QStringLiteral("id")).toInt(-1);
            if (!m_pendingFormats.contains(reqId)) {
                continue;
            }
            const PendingFormat pending = m_pendingFormats.take(reqId);
            const QString formattedCode = obj.value(QStringLiteral("code")).toString();
            if (!pending.cellId.isEmpty()) {
                Q_EMIT formatReadyById(pending.cellId, formattedCode);
            }
            if (pending.cellIndex >= 0) {
                Q_EMIT formatReady(pending.cellIndex, formattedCode);
            }
        } else if (type == QStringLiteral("vars")) {
            QList<KernelVariable> vars;
            const QJsonArray arr = obj.value(QStringLiteral("items")).toArray();
            vars.reserve(arr.size());
            for (const QJsonValue &v : arr) {
                const QJsonObject o = v.toObject();
                vars.append({
                    o.value(QStringLiteral("name")).toString(),
                    o.value(QStringLiteral("type")).toString(),
                    o.value(QStringLiteral("size")).toString(),
                    o.value(QStringLiteral("preview")).toString(),
                });
            }
            Q_EMIT variablesReady(vars);
        } else if (type == QStringLiteral("input_request")) {
            const int id = obj.value(QStringLiteral("id")).toInt(-1);
            if (id != m_activeRequestId) {
                continue;
            }
            m_waitingForInput = true;
            Q_EMIT inputRequested(
                m_activeTask.cellId,
                obj.value(QStringLiteral("prompt")).toString(),
                obj.value(QStringLiteral("password")).toBool());
        } else if (type == QStringLiteral("output_update")) {
            const int id = obj.value(QStringLiteral("id")).toInt(-1);
            if (id != m_activeRequestId) {
                continue;
            }
            const QJsonArray outputs = obj.value(QStringLiteral("outputs")).toArray();
            if (!m_activeTask.cellId.isEmpty()) {
                Q_EMIT cellOutputUpdatedById(m_activeTask.cellId, outputs);
            }
            if (m_activeTask.cellIndex >= 0) {
                Q_EMIT cellOutputUpdated(m_activeTask.cellIndex, outputs);
            }
        } else if (type == QStringLiteral("result")) {
            const int id = obj.value(QStringLiteral("id")).toInt(-1);
            if (id != m_activeRequestId) {
                continue;
            }
            const int execCount = obj.value(QStringLiteral("execution_count")).toInt();
            const QJsonArray outputs = obj.value(QStringLiteral("outputs")).toArray();
            const bool hadError = obj.value(QStringLiteral("had_error")).toBool();
            const int cellIdx = m_activeTask.cellIndex;
            const QString cellId = m_activeTask.cellId;

            m_busy = false;
            m_waitingForInput = false;
            m_activeRequestId = -1;
            if (hadError) {
                m_queue.clear();
            }

            Q_EMIT kernelStateChanged(true, false, QStringLiteral("Python %1 · %2 (ready)").arg(m_pythonVersion, m_backendName));
            if (!cellId.isEmpty()) {
                Q_EMIT cellFinishedById(cellId, execCount, outputs, hadError);
            }
            if (cellIdx >= 0) {
                Q_EMIT cellFinished(cellIdx, execCount, outputs, hadError);
            }
            dispatchNext();
        }
    }
}

void NotebookKernel::onProcessFinished(int, QProcess::ExitStatus)
{
    const bool wasBusy = m_busy;
    const int failedCell = m_activeTask.cellIndex;
    const QString failedCellId = m_activeTask.cellId;

    m_ready = false;
    m_busy = false;
    m_waitingForInput = false;
    m_activeRequestId = -1;
    m_queue.clear();
    m_pendingCompletions.clear();
    m_pendingFormats.clear();

    if (wasBusy && (failedCell >= 0 || !failedCellId.isEmpty())) {
        const QString errOut = m_process ? QString::fromUtf8(m_process->readAllStandardError()).trimmed() : QString();
        QJsonObject errObj;
        errObj.insert(QStringLiteral("output_type"), QStringLiteral("error"));
        errObj.insert(QStringLiteral("ename"), QStringLiteral("KernelExited"));
        errObj.insert(QStringLiteral("evalue"), errOut.isEmpty() ? QStringLiteral("Python kernel terminated") : errOut);
        errObj.insert(QStringLiteral("traceback"), QJsonArray{errObj.value(QStringLiteral("evalue"))});
        if (!failedCellId.isEmpty()) {
            Q_EMIT cellFinishedById(failedCellId, 0, QJsonArray{errObj}, true);
        }
        if (failedCell >= 0) {
            Q_EMIT cellFinished(failedCell, 0, QJsonArray{errObj}, true);
        }
    }

    Q_EMIT kernelStateChanged(false, false, QStringLiteral("Kernel stopped"));
}

void NotebookKernel::interrupt()
{
    m_queue.clear();
    if (!isRunning()) {
        return;
    }
    if (m_waitingForInput) {
        m_waitingForInput = false;
        // Unblock readline if waiting for input
        m_process->write("{\"type\":\"input_reply\",\"value\":\"\"}\n");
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
    m_pendingCompletions.clear();
    m_pendingFormats.clear();
    m_ready = false;
    m_busy = false;
    m_waitingForInput = false;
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
