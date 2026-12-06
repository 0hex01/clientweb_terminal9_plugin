import os
import subprocess
import tempfile
import unittest
from pathlib import Path


PLUGIN = Path(__file__).resolve().parents[1] / "clientweb-terminal9.bash"


class Terminal9PluginTests(unittest.TestCase):
    def invoke(self, *arguments, launcher=None):
        environment = os.environ.copy()
        environment.pop("CLIENTWEB_PLUGIN_ROOT", None)
        environment.pop("CLIENTWEB_LAUNCHER", None)
        if launcher:
            environment["CLIENTWEB_LAUNCHER"] = str(launcher)
        return subprocess.run(
            ["bash", "--noprofile", "--norc", "-c",
             'source "$1"; shift; "$@"', "plugin-test", str(PLUGIN),
             *arguments],
            capture_output=True, text=True, env=environment, check=False)

    def test_clientweb_uses_launcher_override(self):
        with tempfile.TemporaryDirectory() as directory:
            launcher = Path(directory) / "clientweb"
            launcher.write_text(
                "#!/bin/bash\nprintf 'argc=%s\\n' \"$#\"\n"
                "printf '<%s>\\n' \"$@\"\n",
                encoding="utf-8")
            launcher.chmod(0o755)

            result = self.invoke("clientweb", "--version", launcher=launcher)

        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout, "argc=1\n<--version>\n")

    def test_url_supports_search_terms_and_private_mode(self):
        with tempfile.TemporaryDirectory() as directory:
            launcher = Path(directory) / "clientweb"
            launcher.write_text(
                "#!/bin/bash\nprintf 'argc=%s\\n' \"$#\"\n"
                "printf '<%s>\\n' \"$@\"\n",
                encoding="utf-8")
            launcher.chmod(0o755)

            normal = self.invoke("url", "solar", "panel guide",
                                 launcher=launcher)
            private = self.invoke("url", "private", "https://example.com",
                                  launcher=launcher)

        self.assertEqual(normal.returncode, 0, normal.stderr)
        self.assertEqual(normal.stdout, "argc=1\n<solar panel guide>\n")
        self.assertEqual(private.returncode, 0, private.stderr)
        self.assertEqual(private.stdout,
                         "argc=2\n<--private>\n<https://example.com>\n")

    def test_launcher_defaults_to_the_plugin_project(self):
        result = self.invoke("clientweb", "--version")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("clientweb ", result.stdout)

    def test_url_requires_a_target(self):
        result = self.invoke("url")
        self.assertEqual(result.returncode, 2)
        self.assertIn("Usage: url", result.stderr)


if __name__ == "__main__":
    unittest.main()
