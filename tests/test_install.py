"""Tests for install.sh and install.ps1, with a made-up release and the simulated deck.

    python3 -m unittest discover tests      (from the repo root; macOS, Linux, Windows)
"""

import functools
import hashlib
import json
import os
import shutil
import subprocess
import sys
import unittest
import zipfile
from http.server import SimpleHTTPRequestHandler

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from test_playdeck import CODE, OTHER_CODE, PLUGIN, ROOT, Case, mock_device  # noqa: E402


class Quiet(SimpleHTTPRequestHandler):
    def log_message(self, *args):
        pass


class Install(Case):
    def setUp(self):
        super().setUp()
        self.site = os.path.join(self.home, "site")
        self.release("9.8.7")
        port = self.serve(functools.partial(Quiet, directory=self.site))
        url = "http://127.0.0.1:%d/" % port
        os.environ.pop("CLAUDE_CODE_ENTRYPOINT")
        os.environ.update(PLAYDECK_RELEASES=url + "download", PLAYDECK_RELEASE_LIST=url + "list.json",
                          PYTHONDONTWRITEBYTECODE="1")
        for name in ("PLAYDECK_VERSION", "CODEX_HOME", "XDG_CONFIG_HOME"):
            os.environ.pop(name, None)
        self.list(("spotify-v9.9.9", False), ("playdeck-ai-v10.0.0-beta.1", True), ("playdeck-ai-v9.8.7", False),
                  ("playdeck-ai-v1.1.0", False))

    def list(self, *tags):
        with open(os.path.join(self.site, "list.json"), "w", encoding="utf-8") as f:
            json.dump([{"tag_name": t, "prerelease": pre, "draft": False} for t, pre in tags], f)

    def release(self, version):
        """Like release.yml: everything in plugin/scripts, plus the checksums."""
        folder = os.path.join(self.site, "download", "playdeck-ai-v" + version)
        os.makedirs(folder)
        name = "playdeck-helper-%s.zip" % version
        self.zip = os.path.join(folder, name)
        scripts = os.path.join(PLUGIN, "scripts")
        with zipfile.ZipFile(self.zip, "w") as z:
            for where, dirs, files in os.walk(scripts):
                dirs[:] = [d for d in dirs if d != "__pycache__"]
                for f in files:
                    z.write(os.path.join(where, f), os.path.relpath(os.path.join(where, f), scripts))
        with open(self.zip, "rb") as f:
            digest = hashlib.sha256(f.read()).hexdigest()
        with open(os.path.join(folder, "SHA256SUMS.txt"), "w", encoding="utf-8", newline="\n") as f:
            f.write("%s  playdeck-ai-%s.bin\n%s  %s\n" % ("0" * 64, version, digest, name))

    def installers(self):
        """The commands to run, with whatever shells this computer has."""
        sh = shutil.which("sh")
        if sys.platform == "win32":  # Git Bash, if any; "bash" may be WSL's
            sh = next((p for p in (r"C:\Program Files\Git\bin\sh.exe",) if os.path.exists(p)), None)
        if sh:
            yield [sh, os.path.join(ROOT, "install.sh")]
        ps = shutil.which("powershell") or shutil.which("pwsh")
        if ps:
            yield [ps, "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", os.path.join(ROOT, "install.ps1")]

    def run_all(self, *args):
        for cmd in self.installers():
            with self.subTest(os.path.basename(cmd[-1])):
                shutil.rmtree(self.state, True)
                r = subprocess.run(cmd + list(args), stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                                   stderr=subprocess.STDOUT, timeout=90, cwd=self.home)
                yield r.returncode, r.stdout.decode("utf-8", "replace")

    def test_installs_the_newest_release_and_pairs(self):
        for code, out in self.run_all(self.host, CODE):
            self.assertEqual(code, 0, out)
            self.assertIn("helper 9.8.7", out)
            self.assertIn("PAIRED", out)
            self.assertTrue(os.path.exists(os.path.join(self.state, "config.json")))
            for f in self.pd.deck_agents.files() + ["playdeck.py", "run.sh", "run.ps1"]:
                self.assertTrue(os.path.exists(os.path.join(self.pd.HELPER_DIR, *f.split("/"))), f)
            self.assertIn("/api/ping", self.paths())

    def test_connects_the_assistant_named(self):
        for code, out in self.run_all("codex", self.host, CODE):
            self.assertEqual(code, 0, out)
            self.assertIn("Codex: connected.", out)
            self.assertIn("READY", out)
            hooks = os.path.join(self.home, ".codex", "hooks.json")
            with open(hooks, encoding="utf-8") as f:
                self.assertIn("hook --agent codex", f.read())
            os.remove(hooks)

    def test_a_damaged_download_installs_nothing(self):
        with open(self.zip, "ab") as f:
            f.write(b"x")
        for code, out in self.run_all(self.host, CODE):
            self.assertNotEqual(code, 0, out)
            self.assertIn("checksum", " ".join(out.split()))
            self.assertFalse(os.path.exists(self.state))

    def test_a_chosen_release_that_has_no_helper(self):
        os.environ["PLAYDECK_VERSION"] = "1.0.0"
        for code, out in self.run_all(self.host, CODE):
            self.assertNotEqual(code, 0, out)
            self.assertIn("1.1.0 or newer", " ".join(out.split()))

    def test_no_release_yet(self):
        self.list(("spotify-v1.0.0", False))
        for code, out in self.run_all(self.host, CODE):
            self.assertNotEqual(code, 0, out)
            self.assertIn("no Playdeck AI release yet", " ".join(out.split()))

    def test_a_wrong_code_is_said(self):
        for _, out in self.run_all(self.host, OTHER_CODE):
            self.assertIn("another code", out)

    @unittest.skipIf(sys.platform == "win32", "needs a pseudo terminal")
    def test_piped_into_sh_the_questions_reach_the_terminal(self):
        # a stand-in for the helper: the real one could find a real deck
        folder = os.path.dirname(self.zip)
        with zipfile.ZipFile(self.zip, "w") as z:
            z.writestr("playdeck.py", "import sys\nprint(sys.stdin.isatty(), 'got', input('Question? '))\n")
        with open(self.zip, "rb") as f, open(os.path.join(folder, "SHA256SUMS.txt"), "w", encoding="utf-8") as sums:
            sums.write("%s  %s\n" % (hashlib.sha256(f.read()).hexdigest(), os.path.basename(self.zip)))
        import pty
        pid, fd = pty.fork()
        if pid == 0:
            os.execvp("sh", ["sh", "-c", 'cat "$0" | sh', os.path.join(ROOT, "install.sh")])
        out, answered = b"", False
        while True:
            try:
                chunk = os.read(fd, 4096)
            except OSError:
                break
            if not chunk:
                break
            out += chunk
            if b"Question?" in out and not answered:
                answered = True
                os.write(fd, b"yes\n")
        os.close(fd)
        os.waitpid(pid, 0)
        self.assertIn(b"True got yes", out)


if __name__ == "__main__":
    unittest.main()
