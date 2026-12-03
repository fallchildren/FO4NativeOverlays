#!/usr/bin/env python3
"""Prepare Nexus release notes from an annotation, never from a commit message."""
import os
from pathlib import Path
import subprocess
import sys
import uuid


def git(repo, *args):
    return subprocess.check_output(
        ['git', '-C', str(repo), *args], text=True, encoding='utf-8')


def read_changelog(repo, ref, manual='', require=False):
    if ref.startswith('refs/tags/'):
        if git(repo, 'cat-file', '-t', ref).strip() != 'tag':
            raise ValueError('Release tags must be annotated: use git tag -a <version> -F <notes-file>')
        if git(repo, 'rev-parse', ref+'^{commit}') != git(repo, 'rev-parse', 'HEAD'):
            raise ValueError('Release tag does not point at the checked-out commit')
        # Read only the annotation, not its tagger/header or the commit message.
        _, separator, text = git(repo, 'cat-file', 'tag', ref).partition('\n\n')
        if not separator:
            raise ValueError('Release tag has no annotation')
        signature = git(repo, 'for-each-ref', '--format=%(contents:signature)', ref).strip()
        if signature:
            if not text.rstrip().endswith(signature):
                raise ValueError('Cannot separate the tag signature from its annotation')
            text = text.rstrip()[:-len(signature)]
        text = text.strip()
        if not text:
            raise ValueError('Release tag must contain nonempty changelog text')
        return text
    text = manual.strip()
    if require and not text:
        raise ValueError('Manual Nexus uploads require the changelog input')
    return text


def write_github_output(path, text):
    # An annotation is data, not shell code or additional workflow outputs.
    # A fresh delimiter prevents notes containing EOF/output syntax escaping it.
    delimiter = 'NEXUS_CHANGELOG_'+uuid.uuid4().hex
    while delimiter in text.splitlines():
        delimiter = 'NEXUS_CHANGELOG_'+uuid.uuid4().hex
    with Path(path).open('a', encoding='utf-8', newline='\n') as output:
        if text:
            output.write(f'changelog<<{delimiter}\n{text}\n{delimiter}\n')
        else:
            output.write('changelog=\n')


def main():
    try:
        text = read_changelog(
            Path(__file__).resolve().parents[1], os.environ.get('GITHUB_REF', ''),
            os.environ.get('INPUT_CHANGELOG', ''),
            require=os.environ.get('REQUIRE_CHANGELOG', '') == 'true')
        write_github_output(os.environ['GITHUB_OUTPUT'], text)
    except (ValueError, KeyError, OSError, subprocess.CalledProcessError) as error:
        print(f'Changelog preparation failed: {error}', file=sys.stderr)
        return 1
    print('Changelog prepared; no upload performed by this step.')
    return 0


if __name__ == '__main__':
    sys.exit(main())
