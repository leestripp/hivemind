"""Exercise the staging policy without real CLI accounts, binaries or network."""

import runpy
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch


class StageAgentClis(unittest.TestCase):
    def test_codex_runtime(self):
        stage = runpy.run_path(str(Path(__file__).parents[1] / "deploy/stage-agent-clis.py"))
        with tempfile.TemporaryDirectory() as tmp:
            vendor = Path(tmp) / "vendor"
            tools = vendor / "bin"
            tools.mkdir(parents=True)
            (tools / "auth.json").write_text("must never be copied")
            dest = Path(tmp) / "image"
            dest.mkdir()
            (dest / "codex").write_bytes(b"previous")
            args = ["stage", "--dest", str(dest)]
            for name in stage["VERSIONS"]:
                (tools / name).write_bytes(b"\x7fELF")
                args.extend(["--" + name, str(tools / name)])

            def version(command, **kwargs):
                return stage["VERSIONS"][command[0].name]

            with patch("sys.argv", args), patch("subprocess.check_output", version), \
                    patch("subprocess.run") as probe:
                for path in (tools / "codex-code-mode-host", vendor / "codex-path/rg"):
                    with self.assertRaisesRegex(SystemExit, "Missing Codex companion " + path.name):
                        stage["main"]()
                    self.assertEqual((dest / "codex").read_bytes(), b"previous")
                    path.parent.mkdir(exist_ok=True)
                    path.write_bytes(b"\x7fELF")
                probe.reset_mock()
                stage["main"]()
                self.assertEqual([call.args[0][0].name for call in probe.call_args_list],
                                 ["codex-code-mode-host", "rg"])
                self.assertEqual({p.name for p in dest.iterdir()},
                                 {"codex", "icarus", "kimi", "codex-code-mode-host", "rg"})


if __name__ == "__main__":
    unittest.main()
