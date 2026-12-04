import functools
import http.server
import os
import shutil
import subprocess
import sys
import tempfile
import threading
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]
HOST_SYNC_DIR = REPO_ROOT / "keyboards/sofle_pico/keymaps/default/host_sync"
INSTALL_SH = HOST_SYNC_DIR / "install.sh"
INSTALL_PS1 = HOST_SYNC_DIR / "install.ps1"


class _QuietHandler(http.server.SimpleHTTPRequestHandler):
    def log_message(self, format, *args):
        pass


class SofleInstallScriptTests(unittest.TestCase):
    def test_install_sh_syntax_fresh_idempotent_update_and_config_preservation(self):
        syn = subprocess.run(["bash", "-n", str(INSTALL_SH)], capture_output=True, text=True)
        self.assertEqual(syn.returncode, 0, syn.stderr)

        with tempfile.TemporaryDirectory() as tmp:
            tmp_path = Path(tmp)
            webroot = tmp_path / "web"
            install_dir = tmp_path / "install"
            shutil.copytree(HOST_SYNC_DIR, webroot, ignore=shutil.ignore_patterns("__pycache__", "*.pyc"))

            handler = functools.partial(_QuietHandler, directory=str(webroot))
            server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), handler)
            port = server.server_address[1]
            thread = threading.Thread(target=server.serve_forever, daemon=True)
            thread.start()
            try:
                env = os.environ.copy()
                env["SOFLE_SYNC_DIR"] = str(install_dir)
                env["SOFLE_SYNC_BASE_URL"] = f"http://127.0.0.1:{port}"
                env["SOFLE_SYNC_SKIP_UDEV"] = "1"
                env["SOFLE_SYNC_SKIP_SYSTEMD"] = "1"

                # 1. Fresh install
                r1 = subprocess.run(["bash", str(INSTALL_SH)], env=env, capture_output=True, text=True, check=True)
                for fname in (
                    "sofle_sync.py",
                    "sofle_flash.py",
                    "99-sofle-pico-hidraw.rules",
                    "sofle-pico-sync.service",
                    "README.md",
                    "ha_config.example.json",
                    "audio_config.example.json",
                ):
                    self.assertTrue((install_dir / fname).is_file(), f"Missing {fname}")
                    self.assertIn(f"[new]     {fname}", r1.stdout)
                self.assertTrue(os.access(install_dir / "sofle_sync.py", os.X_OK))
                self.assertTrue(os.access(install_dir / "sofle_flash.py", os.X_OK))

                # Add local user configs and ensure repeated run leaves everything untouched
                ha_cfg = install_dir / "ha_config.json"
                au_cfg = install_dir / "audio_config.json"
                ha_cfg.write_text('{"webhook_id": "custom"}\n', encoding="utf-8")
                au_cfg.write_text('{"devices": ["A", "B"]}\n', encoding="utf-8")

                # 2. Re-run with unchanged files -> all [current], user configs preserved
                r2 = subprocess.run(["bash", str(INSTALL_SH)], env=env, capture_output=True, text=True, check=True)
                self.assertNotIn("[new]", r2.stdout)
                self.assertNotIn("[updated]", r2.stdout)
                self.assertIn("[current] sofle_sync.py", r2.stdout)
                self.assertEqual(ha_cfg.read_text(encoding="utf-8"), '{"webhook_id": "custom"}\n')
                self.assertEqual(au_cfg.read_text(encoding="utf-8"), '{"devices": ["A", "B"]}\n')

                # 3. Modify served sofle_sync.py -> only sofle_sync.py shows [updated], configs preserved
                served_sync = webroot / "sofle_sync.py"
                served_sync.write_text(served_sync.read_text(encoding="utf-8") + "\n# updated test marker\n", encoding="utf-8")
                r3 = subprocess.run(["bash", str(INSTALL_SH)], env=env, capture_output=True, text=True, check=True)
                self.assertIn("[updated] sofle_sync.py", r3.stdout)
                self.assertIn("[current] sofle_flash.py", r3.stdout)
                self.assertIn("# updated test marker", (install_dir / "sofle_sync.py").read_text(encoding="utf-8"))
                self.assertEqual(ha_cfg.read_text(encoding="utf-8"), '{"webhook_id": "custom"}\n')
                self.assertEqual(au_cfg.read_text(encoding="utf-8"), '{"devices": ["A", "B"]}\n')
            finally:
                server.shutdown()
                server.server_close()

    def test_install_ps1_powershell51_compatibility(self):
        text = INSTALL_PS1.read_text(encoding="utf-8")
        self.assertIn("#Requires -Version 5.1", text)
        self.assertIn("SecurityProtocolType]::Tls12", text)
        self.assertIn("https://raw.githubusercontent.com/IanBurwell/qmk_firmware/ib-sofle-pico/keyboards/sofle_pico/keymaps/default/host_sync", text)
        # Ensure no PowerShell 7-only operators or $var? interpolation bugs
        code_lines = [line for line in text.splitlines() if not line.lstrip().startswith("#")]
        joined = "\n".join(code_lines)
        self.assertNotIn("??", joined)
        self.assertNotRegex(joined, r"\$[A-Za-z_][A-Za-z0-9_]*\?")
        self.assertNotRegex(joined, r"(?m)\s&&\s")
        self.assertNotRegex(joined, r"(?m)\s\|\|\s")
        # Balanced curly braces check
        self.assertEqual(text.count("{"), text.count("}"))
        # Scheduled Task setup with auto-restart + battery safety + fallback + log path
        self.assertIn('SoflePicoSync', text)
        self.assertIn('Register-ScheduledTask', text)
        self.assertIn('-RestartCount 999', text)
        self.assertIn('-ExecutionTimeLimit ([TimeSpan]::Zero)', text)
        self.assertIn('-AllowStartIfOnBatteries', text)
        self.assertIn('-DontStopIfGoingOnBatteries', text)
        self.assertIn('sofle_sync.log', text)
        # Local file source support (-SourceDir / -Local)
        self.assertIn('[string]$SourceDir = ""', text)
        self.assertIn('[switch]$Local', text)
        self.assertIn('SOFLE_SYNC_SOURCE_DIR', text)
        self.assertIn('Copy-Item -LiteralPath', text)

    def test_install_sh_local_and_source_dir_without_http(self):
        with tempfile.TemporaryDirectory() as tmp:
            tmp_path = Path(tmp)
            src_dir = tmp_path / "src"
            install_dir = tmp_path / "install"
            shutil.copytree(HOST_SYNC_DIR, src_dir, ignore=shutil.ignore_patterns("__pycache__", "*.pyc"))

            env = os.environ.copy()
            env["SOFLE_SYNC_DIR"] = str(install_dir)
            env["SOFLE_SYNC_SKIP_UDEV"] = "1"
            env["SOFLE_SYNC_SKIP_SYSTEMD"] = "1"

            # 1. --local from copied checkout (no HTTP server running)
            r1 = subprocess.run(
                ["bash", str(src_dir / "install.sh"), "--local"],
                env=env,
                capture_output=True,
                text=True,
                check=True,
            )
            self.assertIn(f"Source: {src_dir} (local)", r1.stdout)
            self.assertIn("[new]     sofle_sync.py", r1.stdout)

            # 2. User configs preserved on idempotent re-run with --source-dir
            ha_cfg = install_dir / "ha_config.json"
            ha_cfg.write_text('{"webhook_id": "local-test"}\n', encoding="utf-8")
            r2 = subprocess.run(
                ["bash", str(INSTALL_SH), "--source-dir", str(src_dir)],
                env=env,
                capture_output=True,
                text=True,
                check=True,
            )
            self.assertNotIn("[new]", r2.stdout)
            self.assertNotIn("[updated]", r2.stdout)
            self.assertIn("[current] sofle_sync.py", r2.stdout)
            self.assertEqual(ha_cfg.read_text(encoding="utf-8"), '{"webhook_id": "local-test"}\n')

            # 3. Modify source file -> [updated] without HTTP server
            src_sync = src_dir / "sofle_sync.py"
            src_sync.write_text(src_sync.read_text(encoding="utf-8") + "\n# local update marker\n", encoding="utf-8")
            r3 = subprocess.run(
                ["bash", str(src_dir / "install.sh"), "--local"],
                env=env,
                capture_output=True,
                text=True,
                check=True,
            )
            self.assertIn("[updated] sofle_sync.py", r3.stdout)
            self.assertIn("[current] sofle_flash.py", r3.stdout)
            self.assertIn("# local update marker", (install_dir / "sofle_sync.py").read_text(encoding="utf-8"))
            self.assertEqual(ha_cfg.read_text(encoding="utf-8"), '{"webhook_id": "local-test"}\n')


if __name__ == "__main__":
    unittest.main()
