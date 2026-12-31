"""Unit and HTTP integration tests for Kate Copilot Python backend."""

from __future__ import annotations

import json
import sys
import tempfile
import threading
import unittest
import urllib.request
from pathlib import Path
from unittest import mock

BACKEND_DIR = Path(__file__).resolve().parents[1]
if str(BACKEND_DIR) not in sys.path:
    sys.path.insert(0, str(BACKEND_DIR))

from config import load_config, save_config  # noqa: E402
from providers.anthropic import AnthropicProvider  # noqa: E402
from providers.base import (  # noqa: E402
    ChatMessage,
    ChatRequest,
    CommitMessageRequest,
    CompletionRequest,
    ExtraFileContext,
    InlineEditRequest,
    augment_messages_with_selection,
    build_commit_message_messages,
    build_inline_edit_messages,
    build_rich_fim_prefix,
    clean_commit_message,
    clean_completion,
    clean_inline_edit,
    format_context_block,
    format_selection_focus_block,
)
from providers.gemini import GeminiProvider  # noqa: E402
from providers.github_copilot import (  # noqa: E402
    kate_lang_to_lsp,
    normalize_inline_completion_item,
    normalize_inline_item,
    normalize_quota_payload,
)
from providers.ollama import OllamaProvider  # noqa: E402
from providers.openai_compat import OpenAICompatProvider  # noqa: E402
from server import CopilotHTTPServer, CopilotState  # noqa: E402


class TestHelpers(unittest.TestCase):
    def test_clean_completion_strips_fences_and_overlap(self) -> None:
        raw = "```python\n    return a + b\n```"
        self.assertEqual(clean_completion(raw), "    return a + b")

        # Duplicate prefix tail removal
        self.assertEqual(
            clean_completion("return a + b", prefix="def add(a, b):\n    return "),
            "a + b",
        )

    def test_format_context_block(self) -> None:
        ctx = {
            "active_file": {
                "filename": "main.cpp",
                "language": "cpp",
                "cursor_line": 12,
                "content": "int main() { return 0; }",
            },
            "selection": {
                "text": "return 0;",
                "language": "cpp",
                "start_line": 1,
                "end_line": 1,
            },
        }
        rendered = format_context_block(ctx)
        self.assertIn("main.cpp", rendered)
        self.assertIn("line 12", rendered)
        self.assertIn("return 0;", rendered)
        self.assertIn("context reference", rendered)

    def test_selection_focus_and_message_augmentation(self) -> None:
        ctx = {
            "active_file": {
                "filename": "app.py",
                "language": "Python",
                "cursor_line": 25,
                "content": "\n".join(f"line_{i} = {i}" for i in range(1, 3000)),
            },
            "selection": {
                "filename": "app.py",
                "language": "Python",
                "start_line": 1500,
                "end_line": 1502,
                "text": "line_1500 = 1500\nline_1501 = 1501",
            },
        }
        # Background context should preserve the window around the selected line in large files.
        bg = format_context_block(ctx, include_selection=False)
        self.assertIn("line_1500 = 1500", bg)
        self.assertNotIn("Currently selected code", bg)

        sel_block = format_selection_focus_block(ctx)
        self.assertIn("app.py", sel_block)
        self.assertIn("lines 1500-1502", sel_block)
        self.assertIn("IMPORTANT", sel_block)

        msgs = [
            ChatMessage("user", "Hello"),
            ChatMessage("assistant", "Hello!"),
            ChatMessage("user", "Optimize this"),
        ]
        aug = augment_messages_with_selection(msgs, ctx)
        self.assertEqual(aug[0].content, "Hello")
        self.assertIn("line_1500 = 1500", aug[-1].content)
        self.assertIn("Optimize this", aug[-1].content)

    def test_inline_edit_prompt_and_cleaning(self) -> None:
        req = InlineEditRequest(
            instruction="Convert to a list comprehension",
            selected_text="res = []\nfor x in items:\n    res.append(x * 2)",
            prefix="def double_all(items):\n",
            suffix="\n    return res\n",
            language="Python",
            filename="utils.py",
            start_line=2,
            end_line=4,
        )
        sys_p, usr_p = build_inline_edit_messages(req)
        self.assertIn("<SELECTION>", sys_p)
        self.assertIn("<SELECTION>", usr_p)
        self.assertIn("Convert to a list comprehension", usr_p)

        raw = "```python\nres = [x * 2 for x in items]\n```"
        self.assertEqual(clean_inline_edit(raw, req.selected_text), "res = [x * 2 for x in items]")
        # Preserve trailing newline if original selection had one
        self.assertEqual(clean_inline_edit(raw, req.selected_text + "\n"), "res = [x * 2 for x in items]\n")

    def test_rich_fim_prefix_includes_header_and_neighbor_tabs(self) -> None:
        req = CompletionRequest(
            prefix="int sum(int a, int b) {\n    return ",
            suffix="\n}",
            language="C++",
            filename="math.cpp",
            header_text="#include <vector>\n#include \"math.h\"",
            extra_files=[ExtraFileContext(filename="math.h", language="C++", content="int sum(int a, int b);")],
        )
        rich = build_rich_fim_prefix(req)
        self.assertIn("Related file: math.h", rich)
        self.assertIn("#include <vector>", rich)
        self.assertIn("File: math.cpp (C++)", rich)

    def test_github_copilot_inline_normalization(self) -> None:
        full_text = "def greet(name):\n    return f"
        item = {
            "insertText": "    return f'Hello, {name}!'",
            "range": {"start": {"line": 1, "character": 0}, "end": {"line": 1, "character": 12}},
        }
        self.assertEqual(normalize_inline_item(item, full_text, 1, 12), "'Hello, {name}!'")
        self.assertEqual(kate_lang_to_lsp("ISO C++", "foo.cpp"), "cpp")
        self.assertEqual(kate_lang_to_lsp("", "script.py"), "python")

    def test_github_copilot_inline_preserves_replace_end_range(self) -> None:
        # Exact reproduction of the double-colon bug when cursor sits before an existing ':'
        full_text = "def run_document_agent() -> None:"
        item = {
            "insertText": "def run_document_agent() -> None:\n    pass",
            "range": {"start": {"line": 0, "character": 0}, "end": {"line": 0, "character": 33}},
        }
        norm = normalize_inline_completion_item(item, full_text, 0, 32)
        self.assertIsNotNone(norm)
        assert norm is not None
        self.assertEqual(norm["text"], ":\n    pass")
        self.assertEqual(norm["replace_start"], {"line": 0, "character": 32})
        self.assertEqual(norm["replace_end"], {"line": 0, "character": 33})

        # No-op suggestion matching the existing suffix should be suppressed
        noop_item = {
            "insertText": "def run_document_agent() -> None:",
            "range": {"start": {"line": 0, "character": 0}, "end": {"line": 0, "character": 33}},
        }
        self.assertIsNone(normalize_inline_completion_item(noop_item, full_text, 0, 32))

        # Closing delimiter overwrite (e.g. foo(bar|) -> foo(bar, baz))
        call_text = "foo(bar)"
        call_item = {
            "insertText": "foo(bar, baz)",
            "range": {"start": {"line": 0, "character": 0}, "end": {"line": 0, "character": 8}},
        }
        norm_call = normalize_inline_completion_item(call_item, call_text, 0, 7)
        self.assertIsNotNone(norm_call)
        assert norm_call is not None
        self.assertEqual(norm_call["text"], ", baz)")
        self.assertEqual(norm_call["replace_start"], {"line": 0, "character": 7})
        self.assertEqual(norm_call["replace_end"], {"line": 0, "character": 8})

        # UTF-16 offset handling for non-BMP character (emoji = 2 UTF-16 code units, 1 Python char)
        emoji_text = "s = '😀':"
        emoji_item = {
            "insertText": "s = '😀': pass",
            "range": {"start": {"line": 0, "character": 0}, "end": {"line": 0, "character": 9}},
        }
        norm_emoji = normalize_inline_completion_item(emoji_item, emoji_text, 0, 7)
        self.assertIsNotNone(norm_emoji)
        assert norm_emoji is not None
        self.assertEqual(norm_emoji["text"], ": pass")
        self.assertEqual(norm_emoji["replace_start"], {"line": 0, "character": 7})
        self.assertEqual(norm_emoji["replace_end"], {"line": 0, "character": 8})

    def test_normalize_quota_payload(self) -> None:
        raw = {
            "copilot_plan": "pro",
            "quota_reset_date": "2027-01-01",
            "quota_snapshots": {
                "premium_interactions": {
                    "entitlement": 300,
                    "remaining": 240,
                    "percent_remaining": 80.0,
                    "unlimited": False,
                },
                "completions": {"unlimited": True},
            },
        }
        q = normalize_quota_payload(raw)
        self.assertTrue(q["available"])
        self.assertEqual(q["primary_bucket"], "premium")
        self.assertEqual(q["percent_used"], 20.0)
        self.assertEqual(q["buckets"]["premium"]["used"], 60)
        self.assertTrue(q["buckets"]["completions"]["unlimited"])


class TestProviders(unittest.TestCase):
    def test_ollama_fim_and_stream(self) -> None:
        provider = OllamaProvider("http://127.0.0.1:11434")
        with mock.patch("providers.ollama.http_json", return_value={"response": " + b"}):
            res = provider.complete_fim(CompletionRequest(prefix="return a", suffix="\n", model="qwen2.5-coder"))
        self.assertEqual(res, " + b")

        stream_lines = [
            json.dumps({"message": {"content": "Hello "}, "done": False}),
            json.dumps({"message": {"content": "world"}, "done": True}),
        ]
        with mock.patch("providers.ollama.http_stream_lines", return_value=iter(stream_lines)):
            chunks = list(provider.stream_chat(ChatRequest(messages=[ChatMessage("user", "hi")], model="m")))
        self.assertEqual("".join(chunks), "Hello world")

    def test_openai_fim_and_stream(self) -> None:
        provider = OpenAICompatProvider("https://api.openai.com/v1", api_key="sk-test")
        with mock.patch(
            "providers.openai_compat.http_json",
            return_value={"choices": [{"message": {"content": "x * 2"}}]},
        ):
            res = provider.complete_fim(CompletionRequest(prefix="return ", suffix="", model="gpt-4o-mini"))
        self.assertEqual(res, "x * 2")

        sse_lines = [
            'data: {"choices": [{"delta": {"content": "Hi "}}]}',
            'data: {"choices": [{"delta": {"content": "Kate"}}]}',
            "data: [DONE]",
        ]
        with mock.patch("providers.openai_compat.http_stream_lines", return_value=iter(sse_lines)):
            chunks = list(provider.stream_chat(ChatRequest(messages=[ChatMessage("user", "hi")], model="gpt-4o")))
        self.assertEqual("".join(chunks), "Hi Kate")

    def test_openai_reasoning_content_stream(self) -> None:
        provider = OpenAICompatProvider("http://127.0.0.1:9931/v1")
        sse_lines = [
            'data: {"choices": [{"delta": {"reasoning_content": "Step 1. "}}]}',
            'data: {"choices": [{"delta": {"reasoning_content": "Step 2."}}]}',
            'data: {"choices": [{"delta": {"content": "Final answer"}}]}',
            "data: [DONE]",
        ]
        with mock.patch("providers.openai_compat.http_stream_lines", return_value=iter(sse_lines)):
            chunks = list(provider.stream_chat(ChatRequest(messages=[ChatMessage("user", "hi")], model="inkling")))
        self.assertEqual("".join(chunks), "<think>\nStep 1. Step 2.\n</think>\n\nFinal answer")

        # In inline_edit_mode, reasoning_content must be omitted so only code is returned
        with mock.patch("providers.openai_compat.http_stream_lines", return_value=iter(sse_lines)):
            edit_chunks = list(
                provider.stream_chat(
                    ChatRequest(messages=[ChatMessage("user", "hi")], model="inkling", context={"inline_edit_mode": True})
                )
            )
        self.assertEqual("".join(edit_chunks), "Final answer")

    def test_auto_max_tokens_and_model_limits(self) -> None:
        provider = OpenAICompatProvider("http://127.0.0.1:9931/v1")
        provider._limits_cache.clear()
        models_resp = {
            "data": [
                {
                    "id": "Inkling-2-Mini-IQ4_NL",
                    "aliases": ["ggml-org/Inkling-2-Mini-GGUF:IQ4_NL"],
                    "meta": {"n_ctx": 262144},
                }
            ]
        }
        with mock.patch("providers.openai_compat.http_json", return_value=models_resp):
            limits = provider.query_model_limits("ggml-org/Inkling-2-Mini-GGUF:IQ4_NL")
        self.assertEqual(limits["n_ctx"], 262144)

        captured: dict[str, object] = {}

        def fake_stream(url, payload, headers):
            captured["payload"] = payload
            return iter(['data: {"choices": [{"delta": {"content": "ok"}}]}', "data: [DONE]"])

        with mock.patch("providers.openai_compat.http_stream_lines", side_effect=fake_stream):
            res = "".join(provider.stream_chat(ChatRequest(messages=[ChatMessage("user", "hi")], model="inkling", max_tokens=0)))
        self.assertEqual(res, "ok")
        self.assertNotIn("max_tokens", captured["payload"])  # auto omits max_tokens so server uses full n_ctx
        self.assertNotIn("reasoning_effort", captured["payload"])  # auto omits reasoning_effort

        with mock.patch("providers.openai_compat.http_stream_lines", side_effect=fake_stream):
            res2 = "".join(
                provider.stream_chat(
                    ChatRequest(
                        messages=[ChatMessage("user", "hi")],
                        model="inkling",
                        max_tokens=0,
                        reasoning_effort="low",
                    )
                )
            )
        self.assertEqual(res2, "ok")
        self.assertEqual(captured["payload"]["reasoning_effort"], "low")

    def test_openai_agent_mode_edit_file_tool_loop(self) -> None:
        from providers.agent_tools import execute_agent_tool

        with tempfile.TemporaryDirectory() as tmp:
            nested = Path(tmp) / "sub" / "document_loaders.py"
            nested.parent.mkdir(parents=True, exist_ok=True)
            nested.write_text('url = "https://old.example"\n', encoding="utf-8")

            # Path traversal must be rejected
            res_escape, _ = execute_agent_tool("read_file", {"path": "../../etc/passwd"}, tmp, str(nested))
            self.assertFalse(res_escape["ok"])

            # Simulate streaming tool call using only the active file's basename -> edits nested file -> final answer
            round1 = [
                'data: {"choices": [{"delta": {"tool_calls": [{"index": 0, "id": "call_1", "type": "function", "function": {"name": "edit_file", "arguments": "{\\"path\\": \\"document_loaders.py\\","}}]}}]}',
                'data: {"choices": [{"delta": {"tool_calls": [{"index": 0, "function": {"arguments": " \\"old_text\\": \\"https://old.example\\", \\"new_text\\": \\"https://example.com\\"}"}}]}}]}',
                'data: {"choices": [{"finish_reason": "tool_calls", "delta": {}}]}',
                "data: [DONE]",
            ]
            round2 = [
                'data: {"choices": [{"delta": {"content": "Done, URL updated."}}]}',
                "data: [DONE]",
            ]

            provider = OpenAICompatProvider("http://127.0.0.1:9931/v1")
            calls: list[dict] = []

            def fake_stream(url, payload, headers):
                calls.append(payload)
                return iter(round1 if len(calls) == 1 else round2)

            with mock.patch("providers.openai_compat.http_stream_lines", side_effect=fake_stream):
                out = "".join(
                    provider.stream_chat(
                        ChatRequest(
                            messages=[ChatMessage("user", "Change the URL")],
                            model="inkling",
                            context={
                                "agent_write": True,
                                "workspace_dir": tmp,
                                "active_file": {"filename": "document_loaders.py", "path": str(nested)},
                            },
                        )
                    )
                )

            self.assertEqual(len(calls), 2)
            self.assertIn("tools", calls[0])
            self.assertIn("Edited", out)
            self.assertIn("Done, URL updated.", out)
            self.assertEqual(nested.read_text(encoding="utf-8"), 'url = "https://example.com"\n')

            # Verify edit recorder captures original/updated snapshot & diff line counts for Keep/Undo review
            from providers.agent_tools import begin_edit_recording, end_edit_recording, execute_agent_tool

            recorded: list[dict] = []
            tok = begin_edit_recording(recorded)
            try:
                res, _ = execute_agent_tool(
                    "edit_file",
                    {"path": "document_loaders.py", "old_text": "https://example.com", "new_text": "https://kate-editor.org"},
                    tmp,
                    str(nested),
                    allow_write=True,
                )
            finally:
                end_edit_recording(tok)
            self.assertTrue(res["ok"])
            self.assertEqual(len(recorded), 1)
            self.assertTrue(recorded[0]["existed"])
            self.assertEqual(recorded[0]["original"], 'url = "https://example.com"\n')
            self.assertEqual(recorded[0]["updated"], 'url = "https://kate-editor.org"\n')
            self.assertEqual(recorded[0]["added"], 1)
            self.assertEqual(recorded[0]["removed"], 1)

    def test_readonly_repo_tools_and_explore_subagent(self) -> None:
        from providers.agent_tools import execute_agent_tool

        with tempfile.TemporaryDirectory() as tmp:
            pkg = Path(tmp) / "lang" / "tema3"
            pkg.mkdir(parents=True, exist_ok=True)
            rag = pkg / "rag_system.py"
            prompts = pkg / "prompts.py"
            rag.write_text("from prompts import MULTI_QUERY_PROMPT\n", encoding="utf-8")
            prompts.write_text('MULTI_QUERY_PROMPT = "Generate 3 variants"\n', encoding="utf-8")

            # 1. Read-only mode must block write tools
            blocked, _ = execute_agent_tool(
                "edit_file",
                {"path": "prompts.py", "old_text": "3", "new_text": "5"},
                tmp,
                str(rag),
                allow_write=False,
            )
            self.assertFalse(blocked["ok"])

            # 2. Sibling-relative resolution: rag_system.py -> read_file("prompts.py")
            read_res, _ = execute_agent_tool("read_file", {"path": "prompts.py"}, tmp, str(rag), allow_write=False)
            self.assertTrue(read_res["ok"])
            self.assertIn("MULTI_QUERY_PROMPT", read_res["content"])

            # 3. search_code and find_files across repo
            search_res, _ = execute_agent_tool("search_code", {"query": "MULTI_QUERY_PROMPT"}, tmp, str(rag), allow_write=False)
            self.assertTrue(search_res["ok"])
            self.assertGreaterEqual(search_res["count"], 2)

            find_res, _ = execute_agent_tool("find_files", {"pattern": "*prompt*"}, tmp, str(rag), allow_write=False)
            self.assertTrue(find_res["ok"])
            self.assertIn("lang/tema3/prompts.py", find_res["files"])

            # 4. Normal Chat mode (agent_write=False, repo_access=True) delegates to explore_repo subagent
            parent_round1 = [
                'data: {"choices": [{"delta": {"tool_calls": [{"index": 0, "id": "call_sub", "type": "function", "function": {"name": "explore_repo", "arguments": "{\\"question\\": \\"How many variants does MULTI_QUERY_PROMPT generate?\\"}"}}]}}]}',
                'data: {"choices": [{"finish_reason": "tool_calls", "delta": {}}]}',
                "data: [DONE]",
            ]
            subagent_round1 = [
                'data: {"choices": [{"delta": {"tool_calls": [{"index": 0, "id": "sub_read", "type": "function", "function": {"name": "read_file", "arguments": "{\\"path\\": \\"prompts.py\\"}"}}]}}]}',
                'data: {"choices": [{"finish_reason": "tool_calls", "delta": {}}]}',
                "data: [DONE]",
            ]
            subagent_round2 = [
                'data: {"choices": [{"delta": {"content": "lang/tema3/prompts.py line 1 defines MULTI_QUERY_PROMPT generating 3 variants."}}]}',
                "data: [DONE]",
            ]
            parent_round2 = [
                'data: {"choices": [{"delta": {"content": "MULTI_QUERY_PROMPT generates 3 variants (defined in prompts.py)."}}]}',
                "data: [DONE]",
            ]

            provider = OpenAICompatProvider("http://127.0.0.1:9931/v1")
            calls: list[dict] = []
            seq = [parent_round1, subagent_round1, subagent_round2, parent_round2]

            def fake_stream(url, payload, headers):
                calls.append(payload)
                return iter(seq[len(calls) - 1])

            with mock.patch("providers.openai_compat.http_stream_lines", side_effect=fake_stream):
                out = "".join(
                    provider.stream_chat(
                        ChatRequest(
                            messages=[ChatMessage("user", "si")],
                            model="qwen3",
                            context={
                                "agent_write": False,
                                "repo_access": True,
                                "workspace_dir": tmp,
                                "active_file": {"filename": "rag_system.py", "path": str(rag)},
                            },
                        )
                    )
                )

            self.assertEqual(len(calls), 4)
            # Parent gets read-only tools + explore_repo (NO edit_file/write_file)
            parent_tool_names = {t["function"]["name"] for t in calls[0]["tools"]}
            self.assertIn("explore_repo", parent_tool_names)
            self.assertIn("read_file", parent_tool_names)
            self.assertNotIn("edit_file", parent_tool_names)
            # Subagent must NOT get explore_repo (prevents recursion) or write tools
            sub_tool_names = {t["function"]["name"] for t in calls[1]["tools"]}
            self.assertNotIn("explore_repo", sub_tool_names)
            self.assertNotIn("edit_file", sub_tool_names)
            self.assertIn("Subagent (Repo Explorer)", out)
            self.assertIn("3 variants", out)

    def test_gemini_fim_and_stream(self) -> None:
        provider = GeminiProvider("https://generativelanguage.googleapis.com/v1beta", api_key="gm-test")
        with mock.patch(
            "providers.gemini.http_json",
            return_value={"candidates": [{"content": {"parts": [{"text": "42"}]}}]},
        ):
            res = provider.complete_fim(CompletionRequest(prefix="const n = ", suffix=";", model="gemini-2.5-flash"))
        self.assertEqual(res, "42")

        sse_lines = [
            'data: {"candidates": [{"content": {"parts": [{"text": "Hello "}]}}]}',
            'data: {"candidates": [{"content": {"parts": [{"text": "Gemini"}]}}]}',
        ]
        with mock.patch("providers.gemini.http_stream_lines", return_value=iter(sse_lines)):
            chunks = list(provider.stream_chat(ChatRequest(messages=[ChatMessage("user", "hi")], model="gemini-2.5-pro")))
        self.assertEqual("".join(chunks), "Hello Gemini")

    def test_anthropic_fim_and_stream(self) -> None:
        provider = AnthropicProvider("https://api.anthropic.com/v1", api_key="ant-test")
        with mock.patch(
            "providers.anthropic.http_json",
            return_value={"content": [{"type": "text", "text": "true"}]},
        ):
            res = provider.complete_fim(CompletionRequest(prefix="return ", suffix=";", model="claude-haiku-4-5"))
        self.assertEqual(res, "true")

        sse_lines = [
            'data: {"type": "content_block_delta", "delta": {"type": "text_delta", "text": "Hello "}}',
            'data: {"type": "content_block_delta", "delta": {"type": "text_delta", "text": "Claude"}}',
            'data: {"type": "message_stop"}',
        ]
        with mock.patch("providers.anthropic.http_stream_lines", return_value=iter(sse_lines)):
            chunks = list(provider.stream_chat(ChatRequest(messages=[ChatMessage("user", "hi")], model="claude-sonnet-4-5")))
        self.assertEqual("".join(chunks), "Hello Claude")


class TestHTTPServer(unittest.TestCase):
    def setUp(self) -> None:
        self.tmpdir = tempfile.TemporaryDirectory()
        self.cfg_path = Path(self.tmpdir.name) / "config.json"
        save_config({}, self.cfg_path)
        self.state = CopilotState(self.cfg_path)
        self.server = CopilotHTTPServer(("127.0.0.1", 0), self.state)
        self.port = self.server.server_address[1]
        self.thread = threading.Thread(target=self.server.serve_forever, daemon=True)
        self.thread.start()

    def tearDown(self) -> None:
        self.server.shutdown()
        self.server.server_close()
        self.thread.join(timeout=2)
        self.tmpdir.cleanup()

    def _url(self, path: str) -> str:
        return f"http://127.0.0.1:{self.port}{path}"

    def test_health_and_config_roundtrip(self) -> None:
        with urllib.request.urlopen(self._url("/health")) as resp:
            data = json.loads(resp.read().decode("utf-8"))
        self.assertEqual(data["status"], "ok")
        self.assertIn("ollama", data["providers"])
        self.assertIn("gemini", data["providers"])

        new_cfg = {"chat": {"provider": "gemini", "model": "gemini-2.5-pro"}}
        req = urllib.request.Request(
            self._url("/config"),
            data=json.dumps(new_cfg).encode("utf-8"),
            headers={"Content-Type": "application/json"},
            method="POST",
        )
        with urllib.request.urlopen(req) as resp:
            updated = json.loads(resp.read().decode("utf-8"))
        self.assertEqual(updated["chat"]["provider"], "gemini")
        self.assertEqual(load_config(self.cfg_path)["chat"]["model"], "gemini-2.5-pro")

    def test_complete_and_chat_sse_endpoints(self) -> None:
        fake_provider = mock.MagicMock()
        fake_provider.complete_fim_items.return_value = [
            {
                "text": "std::cout << msg << std::endl;",
                "replace_start": {"line": 1, "character": 4},
                "replace_end": {"line": 1, "character": 5},
            },
            {"text": "std::cerr << msg << std::endl;"},
        ]
        fake_provider.stream_chat.return_value = iter(["Part 1. ", "Part 2."])

        with mock.patch("server.create_provider", return_value=fake_provider):
            req = urllib.request.Request(
                self._url("/complete"),
                data=json.dumps({"prefix": "void log(auto msg) {\n    ", "suffix": "\n}"}).encode("utf-8"),
                headers={"Content-Type": "application/json"},
                method="POST",
            )
            with urllib.request.urlopen(req) as resp:
                comp = json.loads(resp.read().decode("utf-8"))
            self.assertEqual(comp["completion"], "std::cout << msg << std::endl;")
            self.assertEqual(len(comp["completions"]), 2)
            self.assertEqual(len(comp["completion_items"]), 2)
            self.assertEqual(comp["completion_items"][0]["replace_end"], {"line": 1, "character": 5})

            chat_req = urllib.request.Request(
                self._url("/chat"),
                data=json.dumps({"messages": [{"role": "user", "content": "Explain this"}], "stream": True}).encode("utf-8"),
                headers={"Content-Type": "application/json"},
                method="POST",
            )
            with urllib.request.urlopen(chat_req) as resp:
                raw_sse = resp.read().decode("utf-8")
            events = [
                json.loads(line[5:].strip())
                for line in raw_sse.splitlines()
                if line.startswith("data:")
            ]
            combined = "".join(ev.get("delta", "") for ev in events)
            self.assertEqual(combined, "Part 1. Part 2.")
            self.assertTrue(events[-1].get("done"))

        # Verify /usage and /usage/accepted endpoints
        acc_req = urllib.request.Request(
            self._url("/usage/accepted"),
            data=b"{}",
            headers={"Content-Type": "application/json"},
            method="POST",
        )
        with urllib.request.urlopen(acc_req) as resp:
            acc_data = json.loads(resp.read().decode("utf-8"))
        self.assertEqual(acc_data["session"]["completions_accepted"], 1)

        with urllib.request.urlopen(self._url("/usage")) as resp:
            usage = json.loads(resp.read().decode("utf-8"))
        self.assertEqual(usage["session"]["completions_requested"], 1)
        self.assertEqual(usage["session"]["chat_requests"], 1)
        self.assertGreater(usage["session"]["total_tokens"], 0)

    def test_inline_edit_endpoint_sse_and_json(self) -> None:
        fake_provider = mock.MagicMock()
        fake_provider.stream_chat.side_effect = [
            iter(["```python\n", "return a + b\n", "```"]),
            iter(["```python\n", "return a * b\n", "```"]),
        ]

        with mock.patch("server.create_provider", return_value=fake_provider):
            edit_req = urllib.request.Request(
                self._url("/edit"),
                data=json.dumps(
                    {
                        "instruction": "Add a and b",
                        "selected_text": "return 0",
                        "prefix": "def f(a, b):\n    ",
                        "suffix": "\n",
                        "language": "Python",
                        "filename": "math.py",
                        "start_line": 2,
                        "end_line": 2,
                        "stream": True,
                    }
                ).encode("utf-8"),
                headers={"Content-Type": "application/json"},
                method="POST",
            )
            with urllib.request.urlopen(edit_req) as resp:
                raw_sse = resp.read().decode("utf-8")
            events = [
                json.loads(line[5:].strip())
                for line in raw_sse.splitlines()
                if line.startswith("data:")
            ]
            self.assertTrue(events[-1].get("done"))
            self.assertEqual(events[-1].get("cleaned"), "return a + b")

            edit_req_sync = urllib.request.Request(
                self._url("/edit"),
                data=json.dumps(
                    {
                        "instruction": "Multiply a and b",
                        "selected_text": "return 0",
                        "stream": False,
                    }
                ).encode("utf-8"),
                headers={"Content-Type": "application/json"},
                method="POST",
            )
            with urllib.request.urlopen(edit_req_sync) as resp:
                sync_data = json.loads(resp.read().decode("utf-8"))
            self.assertEqual(sync_data["code"], "return a * b")

    def test_model_info_endpoint(self) -> None:
        fake_provider = mock.MagicMock()
        fake_provider.get_model_context_window.return_value = 262144
        with mock.patch("server.create_provider", return_value=fake_provider):
            with urllib.request.urlopen(self._url("/model-info?provider=openai&model=inkling")) as resp:
                info = json.loads(resp.read().decode("utf-8"))
        self.assertEqual(info["provider"], "openai")
        self.assertEqual(info["model"], "inkling")
        self.assertEqual(info["context_window"], 262144)

    def test_commit_message_prompt_cleaning_and_endpoint(self) -> None:
        req = CommitMessageRequest(
            branch="main",
            staged_only=True,
            status_summary="M src/app.cpp\nA src/helper.cpp",
            diff_stat="2 files changed, 18 insertions(+), 3 deletions(-)",
            diff="diff --git a/src/app.cpp b/src/app.cpp\n+int helper() { return 42; }",
            recent_commits=["feat(ui): add dark theme", "fix(git): handle unborn head"],
        )
        sys_p, usr_p = build_commit_message_messages(req)
        self.assertIn("single-line commit subject", sys_p)
        self.assertIn("feat(ui): add dark theme", usr_p)
        self.assertIn("src/app.cpp", usr_p)

        self.assertEqual(
            clean_commit_message("<think>\nLet me analyze the diff...\n</think>\n\n`feat(git): add AI commit summary`"),
            "feat(git): add AI commit summary",
        )
        self.assertEqual(
            clean_commit_message("Commit message: \"Fix cursor offset alignment\"\n\nExtra explanation."),
            "Fix cursor offset alignment",
        )

        fake_provider = mock.MagicMock()
        fake_provider.stream_chat.return_value = iter(["<think>checking</think>\n", "feat(git): add AI commit generator\n"])
        with mock.patch("server.create_provider", return_value=fake_provider):
            cm_req = urllib.request.Request(
                self._url("/commit-message"),
                data=json.dumps(
                    {
                        "branch": "main",
                        "staged_only": True,
                        "status_summary": "M gitlenswidget.cpp",
                        "diff": "+addAiButton();",
                    }
                ).encode("utf-8"),
                headers={"Content-Type": "application/json"},
                method="POST",
            )
            with urllib.request.urlopen(cm_req) as resp:
                data = json.loads(resp.read().decode("utf-8"))
        self.assertEqual(data["message"], "feat(git): add AI commit generator")
        self.assertIn("latency_ms", data)


if __name__ == "__main__":
    unittest.main()
