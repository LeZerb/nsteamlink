#!/usr/bin/env python3
"""Regression checks for build provenance and the HOME forwarder loader."""
import importlib.util
import json
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]


class ReleaseTests(unittest.TestCase):
    def test_identity_tracks_commits_and_dirty_without_reconfigure(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            def run(*args):
                return subprocess.check_output(args, cwd=root, stderr=subprocess.DEVNULL, text=True).strip()
            run('git', 'init')
            run('git', 'config', 'user.email', 'test@example.invalid')
            run('git', 'config', 'user.name', 'Release Test')
            (root / 'source.c').write_text('first')
            run('git', 'add', 'source.c')
            run('git', 'commit', '-m', 'first')
            def identity():
                run('cmake', '-DSOURCE_DIR=' + str(root), '-DOUTPUT_DIR=' + str(root / 'generated'),
                    '-DAPP_VERSION=0.1.0', '-P', str(ROOT / 'cmake/BuildIdentity.cmake'))
                return json.loads((root / 'generated/build_identity.json').read_text())
            first = identity()
            self.assertFalse(first['dirty'])
            self.assertEqual(first['display_version'], '0.1.0+' + run('git', 'rev-parse', '--short=7', 'HEAD'))
            short = run('git', 'rev-parse', '--short=7', 'HEAD')
            self.assertEqual(first['build'], f'dev ({short})')
            for tag, shown in (('other', 'dev'), ('v0.1.0', 'v0.1.0'), ('0.1.9', '0.1.9'), ('0.1.10', '0.1.10')):
                run('git', 'tag', tag)
                self.assertEqual(identity()['build'], f'{shown} ({short})')
            stamp = (root / 'generated/build_identity.h').stat().st_mtime_ns
            identity()
            self.assertEqual(stamp, (root / 'generated/build_identity.h').stat().st_mtime_ns)
            (root / 'source.c').write_text('second')
            self.assertTrue(identity()['dirty'])
            self.assertTrue(identity()['display_version'].endswith('.d'))
            self.assertEqual(identity()['build'], f'0.1.10 ({short}-dirty)')
            run('git', 'commit', '-am', 'second')
            second = identity()
            self.assertFalse(second['dirty'])
            self.assertTrue(second['build'].startswith('dev ('))
            self.assertNotEqual(first['commit'], second['commit'])

    def test_forwarder_retains_loader_mapping_permissions(self):
        spec = importlib.util.spec_from_file_location('shortcut', ROOT / 'scripts/build-shortcut.py')
        module = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(module)
        config = module.loader_config(ROOT)
        for field in ('program_id', 'program_id_range_min', 'program_id_range_max'):
            self.assertEqual(config[field], '0x01004e534c4b1000')
        calls = next(k['value'] for k in config['kernel_capabilities'] if k['type'] == 'syscalls')
        self.assertEqual(calls['svcSetProcessMemoryPermission'], '0x73')
        self.assertEqual(calls['svcMapProcessCodeMemory'], '0x77')
        self.assertEqual(calls['svcUnmapProcessCodeMemory'], '0x78')


if __name__ == '__main__':
    unittest.main()
