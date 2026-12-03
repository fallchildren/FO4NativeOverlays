"""Local-only release-note extraction; never contacts GitHub or Nexus."""
from pathlib import Path
import subprocess
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import patch
import release_changelog as notes


class ChangelogTests(unittest.TestCase):
    def setUp(self):
        self.directory = tempfile.TemporaryDirectory()
        self.addCleanup(self.directory.cleanup)
        self.repo = Path(self.directory.name)
        self.git('init', '-q')
        self.git('config', 'user.name', 'Release fixture')
        self.git('config', 'user.email', 'release@example.invalid')
        self.git('config', 'commit.gpgSign', 'false')
        self.git('config', 'tag.gpgSign', 'false')
        self.git('commit', '-q', '--allow-empty', '-m', 'Private implementation details, not release notes')

    def git(self, *args, **kwargs):
        return subprocess.check_output(
            ['git', '-C', str(self.repo), *args], text=True, encoding='utf-8', **kwargs).strip()

    def raw_tag(self, message):
        commit = self.git('rev-parse', 'HEAD')
        value = (f'object {commit}\ntype commit\ntag 1.2.0\n'
                 'tagger Release fixture <release@example.invalid> 1 +0000\n\n'+message)
        obj = self.git('hash-object', '-t', 'tag', '-w', '--stdin', input=value)
        self.git('update-ref', 'refs/tags/1.2.0', obj)

    def test_entire_annotation_preserves_lines_and_unicode(self):
        text = '- New materials.\n- Non-blocking shader compilation.\n\nUTF-8: métal\n$(touch injected)'
        self.git('tag', '-a', '1.2.0', '-m', text)
        self.assertEqual(notes.read_changelog(self.repo, 'refs/tags/1.2.0', 'manual override'), text)
        self.assertFalse((self.repo/'injected').exists())

    def test_lightweight_tag_does_not_fall_back_to_commit_message(self):
        self.git('tag', '1.2.0')
        with self.assertRaisesRegex(ValueError, 'must be annotated'):
            notes.read_changelog(self.repo, 'refs/tags/1.2.0')

    def test_empty_annotation_rejected(self):
        self.raw_tag('\n \n')
        with self.assertRaisesRegex(ValueError, 'nonempty changelog'):
            notes.read_changelog(self.repo, 'refs/tags/1.2.0')

    def test_tag_must_match_checkout(self):
        self.git('tag', '-a', '1.2.0', '-m', 'Release notes')
        self.git('commit', '-q', '--allow-empty', '-m', 'Newer checkout')
        with self.assertRaisesRegex(ValueError, 'checked-out commit'):
            notes.read_changelog(self.repo, 'refs/tags/1.2.0')

    def test_signature_is_not_part_of_notes(self):
        # A parser fixture, not a cryptographic signature-verification test.
        self.raw_tag('Release notes\n\n-----BEGIN PGP SIGNATURE-----\nfixture\n-----END PGP SIGNATURE-----\n')
        self.assertEqual(notes.read_changelog(self.repo, 'refs/tags/1.2.0'), 'Release notes')

    def test_manual_upload_requires_notes_but_build_only_does_not(self):
        self.assertEqual(notes.read_changelog(self.repo, 'refs/heads/main'), '')
        self.assertEqual(notes.read_changelog(self.repo, 'refs/heads/main', '  Manual notes\n', True), 'Manual notes')
        with self.assertRaisesRegex(ValueError, 'Manual Nexus uploads require'):
            notes.read_changelog(self.repo, 'refs/heads/main', ' \n', True)

    def test_multiline_output_cannot_escape_its_delimiter(self):
        text = 'First line\nNEXUS_CHANGELOG_collision\nEOF\nother=not-an-output\nLast line'
        output = self.repo/'output'
        values = [SimpleNamespace(hex='collision'), SimpleNamespace(hex='safe')]
        with patch.object(notes.uuid, 'uuid4', side_effect=values):
            notes.write_github_output(output, text)
        self.assertEqual(output.read_text(), 'changelog<<NEXUS_CHANGELOG_safe\n'+text+'\nNEXUS_CHANGELOG_safe\n')

    def test_empty_output_is_explicit_and_appended(self):
        output = self.repo/'output'
        output.write_text('existing=value\n')
        notes.write_github_output(output, '')
        self.assertEqual(output.read_text(), 'existing=value\nchangelog=\n')


if __name__ == '__main__':
    unittest.main()
