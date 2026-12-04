import os
import subprocess
import tempfile
import textwrap
import unittest
from pathlib import Path

import yaml

REPO_ROOT = Path(__file__).resolve().parents[3]
WORKFLOW_PATH = REPO_ROOT / ".github/workflows/build_sofle_pico.yml"


def _extract_version_script() -> str:
    data = yaml.safe_load(WORKFLOW_PATH.read_text(encoding="utf-8"))
    steps = data["jobs"]["tag_and_release"]["steps"]
    step = next(s for s in steps if s.get("id") == "version")
    run_block = step["run"]
    prefix = "python3 - <<'EOF'\n"
    idx = run_block.index(prefix) + len(prefix)
    end_idx = run_block.rindex("\nEOF")
    return textwrap.dedent(run_block[idx:end_idx])


class SofleWorkflowTests(unittest.TestCase):
    def test_workflow_yaml_structure_and_guards(self):
        data = yaml.safe_load(WORKFLOW_PATH.read_text(encoding="utf-8"))
        # PyYAML parses YAML 1.1 'on' key as boolean True
        triggers = data.get("on", data.get(True))
        self.assertIsInstance(triggers, dict)
        self.assertEqual(data["permissions"], {"contents": "write"})
        self.assertEqual(data["concurrency"]["cancel-in-progress"], False)
        self.assertEqual(triggers["push"]["branches"], ["ib-sofle-pico"])
        self.assertIn("!keyboards/sofle_pico/keymaps/default/host_sync/**", triggers["push"]["paths"])
        self.assertIn(".github/workflows/build_sofle_pico.yml", triggers["push"]["paths"])
        self.assertEqual(triggers["workflow_dispatch"]["inputs"]["bump"]["default"], "patch")

        build_job = data["jobs"]["build"]
        self.assertEqual(build_job["container"], "ghcr.io/qmk/qmk_cli")
        build_cmds = "\n".join(s.get("run", "") for s in build_job["steps"])
        for sub in ("lib/chibios", "lib/chibios-contrib", "lib/pico-sdk", "lib/printf"):
            self.assertIn(sub, build_cmds)
        self.assertIn("qmk compile -kb sofle_pico -km default", build_cmds)
        self.assertIn("sofle_flash.validate_uf2_bytes", build_cmds)

        rel_job = data["jobs"]["tag_and_release"]
        self.assertEqual(rel_job["needs"], "build")
        self.assertIn("IanBurwell/qmk_firmware", rel_job["if"])
        rel_cmds = "\n".join(s.get("run", "") for s in rel_job["steps"])
        self.assertIn("gh release create", rel_cmds)

    def _run_version_step(self, repo_dir: Path, event_name: str = "push", bump: str = "patch") -> dict[str, str]:
        script = _extract_version_script()
        gh_out = repo_dir / "gh_output.txt"
        gh_out.write_text("", encoding="utf-8")
        env = os.environ.copy()
        env["GITHUB_OUTPUT"] = str(gh_out)
        env["EVENT_NAME"] = event_name
        env["INPUT_BUMP"] = bump
        subprocess.run(["python3", "-c", script], cwd=repo_dir, env=env, check=True, capture_output=True, text=True)
        out = {}
        for line in gh_out.read_text(encoding="utf-8").splitlines():
            k, v = line.split("=", 1)
            out[k] = v
        return out

    def _git(self, repo_dir: Path, *args: str) -> str:
        res = subprocess.run(["git", *args], cwd=repo_dir, check=True, capture_output=True, text=True)
        return res.stdout.strip()

    def test_incremental_tagging_semver_sorting_overrides_and_idempotency(self):
        with tempfile.TemporaryDirectory() as tmp:
            tmp_path = Path(tmp)
            origin = tmp_path / "origin.git"
            work = tmp_path / "work"
            subprocess.run(["git", "init", "--bare", str(origin)], check=True, capture_output=True)
            subprocess.run(["git", "clone", str(origin), str(work)], check=True, capture_output=True)
            self._git(work, "config", "user.name", "Test")
            self._git(work, "config", "user.email", "test@example.com")

            (work / "keymap.c").write_text("v1\n", encoding="utf-8")
            self._git(work, "add", "keymap.c")
            self._git(work, "commit", "-m", "Initial firmware")
            # Seed unrelated upstream QMK tags that must be ignored
            for upstream_tag in ("v4.0", "0.27.0", "planck-6.1"):
                self._git(work, "tag", upstream_tag)
            self._git(work, "push", "origin", "--all")
            self._git(work, "push", "origin", "--tags")

            # 1. No sofle-pico-v* tag yet -> sofle-pico-v1.0.0
            res1 = self._run_version_step(work, "push", "patch")
            self.assertEqual(res1, {"new_tag": "sofle-pico-v1.0.0", "prev_tag": "", "skip": "false"})
            self._git(work, "tag", "-a", res1["new_tag"], "-m", res1["new_tag"])
            self._git(work, "push", "origin", f"refs/tags/{res1['new_tag']}")

            # 2. Same HEAD -> idempotent skip=true
            res2 = self._run_version_step(work, "push", "patch")
            self.assertEqual(res2, {"new_tag": "sofle-pico-v1.0.0", "prev_tag": "sofle-pico-v1.0.0", "skip": "true"})

            # 3. Numeric sorting check: v1.0.9 > v1.0.2 -> next is v1.0.10
            (work / "keymap.c").write_text("v2\n", encoding="utf-8")
            self._git(work, "commit", "-am", "Second commit")
            self._git(work, "tag", "-a", "sofle-pico-v1.0.2", "-m", "v1.0.2")
            self._git(work, "tag", "-a", "sofle-pico-v1.0.9", "-m", "v1.0.9")
            self._git(work, "push", "origin", "--tags")

            (work / "keymap.c").write_text("v3\n", encoding="utf-8")
            self._git(work, "commit", "-am", "Patch tweak")
            res3 = self._run_version_step(work, "push", "patch")
            self.assertEqual(res3, {"new_tag": "sofle-pico-v1.0.10", "prev_tag": "sofle-pico-v1.0.9", "skip": "false"})
            self._git(work, "tag", "-a", res3["new_tag"], "-m", res3["new_tag"])
            self._git(work, "push", "origin", "--tags")

            # 4. #minor and #major commit message triggers & workflow_dispatch override
            (work / "keymap.c").write_text("v4\n", encoding="utf-8")
            self._git(work, "commit", "-am", "Add minor feature #minor")
            res4 = self._run_version_step(work, "push", "patch")
            self.assertEqual(res4, {"new_tag": "sofle-pico-v1.1.0", "prev_tag": "sofle-pico-v1.0.10", "skip": "false"})

            # Same un-tagged commit with workflow_dispatch major override
            res5 = self._run_version_step(work, "workflow_dispatch", "major")
            self.assertEqual(res5, {"new_tag": "sofle-pico-v2.0.0", "prev_tag": "sofle-pico-v1.0.10", "skip": "false"})
            self._git(work, "tag", "-a", res5["new_tag"], "-m", res5["new_tag"])
            self._git(work, "push", "origin", "--tags")

            (work / "keymap.c").write_text("v5\n", encoding="utf-8")
            self._git(work, "commit", "-am", "Breaking layout #major")
            res6 = self._run_version_step(work, "push", "patch")
            self.assertEqual(res6, {"new_tag": "sofle-pico-v3.0.0", "prev_tag": "sofle-pico-v2.0.0", "skip": "false"})


if __name__ == "__main__":
    unittest.main()
