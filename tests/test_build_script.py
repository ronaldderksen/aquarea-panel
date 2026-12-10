"""Check build profile routing without a real ESP-IDF installation or a board."""

import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest


class BuildScriptTest(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory(prefix="aquarea-build-script-")
        self.addCleanup(self.temporary.cleanup)
        self.root = Path(self.temporary.name)
        self.project = self.root / "project checkout"
        self.project.mkdir()
        self.script = self.project / "build.sh"
        shutil.copy2(Path(__file__).resolve().parents[1] / "build.sh", self.script)
        self.log = self.root / "invocation.json"
        self.environment = dict(os.environ, AQUAREA_TEST_LOG=str(self.log))
        self.environment.pop("IDF_PATH", None)

    def fake_idf(self, path):
        tools = path / "bin"
        tools.mkdir(parents=True)
        (path / "export.sh").write_text(
            'export PATH="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)/bin:$PATH"\n'
        )
        command = tools / "idf.py"
        command.write_text(
            '#!/usr/bin/env python3\n'
            'import json, os, sys\n'
            'from pathlib import Path\n'
            'Path(os.environ["AQUAREA_TEST_LOG"]).write_text(json.dumps(sys.argv[1:]))\n'
        )
        command.chmod(0o755)
        return path

    def invoke(self, *arguments):
        return subprocess.run(
            [str(self.script), *arguments], cwd="/tmp", env=self.environment,
            capture_output=True, text=True, timeout=10,
        )

    def assert_profile(self, result, profile, chip):
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(json.loads(self.log.read_text()), [
            '-C', str(self.project / 'targets' / profile),
            '-B', str(self.project / 'build' / profile),
            '-D', f'IDF_TARGET={chip}', 'build',
        ])

    def test_explicit_idf_path_is_used_instead_of_neighbor(self):
        self.fake_idf(self.root / "esp-idf")
        external = self.fake_idf(self.root / "external installation")
        # A broken neighboring export must never be sourced when IDF_PATH is set.
        (self.root / "esp-idf/export.sh").write_text('exit 99\n')
        self.environment['IDF_PATH'] = str(external)
        self.assert_profile(self.invoke('s3'), 's3', 'esp32s3')

    def test_neighboring_installation_builds_explicit_p4(self):
        self.fake_idf(self.root / "esp-idf")
        self.assert_profile(self.invoke('p4'), 'p4', 'esp32p4')

    def test_desktop_default_and_explicit_profile_skip_idf(self):
        tools = self.root / "desktop tools"
        tools.mkdir()
        command = tools / "cmake"
        command.write_text(
            '#!/usr/bin/env python3\n'
            'import json, os, sys\n'
            'with open(os.environ["AQUAREA_TEST_LOG"], "a") as log:\n'
            '    log.write(json.dumps(sys.argv[1:]) + "\\n")\n'
        )
        command.chmod(0o755)
        self.environment['PATH'] = str(tools) + os.pathsep + self.environment['PATH']
        broken_idf = self.fake_idf(self.root / "esp-idf")
        (broken_idf / "export.sh").write_text('exit 99\n')
        self.environment['IDF_PATH'] = str(broken_idf)
        for arguments in [(), ('desktop',)]:
            with self.subTest(arguments=arguments):
                self.log.unlink(missing_ok=True)
                result = self.invoke(*arguments)
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertEqual(
                    [json.loads(line) for line in self.log.read_text().splitlines()],
                    [
                        ['-S', str(self.project / 'targets' / 'desktop'),
                         '-B', str(self.project / 'build' / 'desktop')],
                        ['--build', str(self.project / 'build' / 'desktop'), '--parallel'],
                    ],
                )

    def test_missing_installation_reports_how_to_activate_idf(self):
        result = self.invoke('p4')
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('source /path/to/esp-idf/export.sh', result.stderr)
        self.assertFalse(self.log.exists())

    def test_help_and_invalid_profile_do_not_require_idf(self):
        self.assertEqual(self.invoke('--help').returncode, 0)
        self.assertEqual(self.invoke('unknown').returncode, 2)
        self.assertEqual(self.invoke('p4', 's3').returncode, 2)
        self.assertFalse(self.log.exists())


if __name__ == '__main__':
    unittest.main()
