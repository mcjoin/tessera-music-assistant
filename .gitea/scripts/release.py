#!/usr/bin/env python3
"""The release of a tag. Used by .gitea/workflows/release.yml, needs Python alone.

    release.py notes v1.2.0-beta1 notes.md     check the tag against the manifest, write its changelog section
    release.py publish v1.2.0-beta1 notes.md   make the release on Gitea, or bring it up to date (API, TOKEN)
"""
import json
import os
import re
import sys
import urllib.error
import urllib.request
from pathlib import Path


def parse(tag):
    found = re.fullmatch(r'v(\d+\.\d+\.\d+)(-beta[0-9A-Za-z.-]*)?', tag)
    if not found:
        raise SystemExit(f'::error::{tag}: a tag is v1.2.0, or v1.2.0-beta1 for a beta')
    return found[1], bool(found[2])


def notes(tag, target):
    version, beta = parse(tag)
    manifest = re.search(r'^version:\s*["\']?([0-9.]+)', Path('tessera-plugin.yaml').read_text('utf-8'), re.M)
    if not manifest or manifest[1] != version:
        raise SystemExit(f'::error::{tag}: tessera-plugin.yaml has version {manifest and manifest[1]}, not {version}')
    section = re.search(rf'^## {re.escape(version)}[^\n]*\n(.*?)(?=^## |\Z)',
                        Path('CHANGELOG.md').read_text('utf-8'), re.M | re.S)
    if not section or not section[1].strip():
        raise SystemExit(f'::error::{tag}: CHANGELOG.md has nothing under "## {version}"')
    Path(target).write_text(section[1].strip() + '\n', 'utf-8')
    if out := os.environ.get('GITHUB_OUTPUT'):
        with open(out, 'a', encoding='utf-8') as file:
            file.write(f'beta={str(beta).lower()}\n')
    print(f'{tag}: version {version}, {"beta" if beta else "full release"}')


def call(method, path, body=None):
    request = urllib.request.Request(
        os.environ['API'] + path, method=method, data=None if body is None else json.dumps(body).encode(),
        headers={'Authorization': 'token ' + os.environ['TOKEN'], 'Content-Type': 'application/json'})
    with urllib.request.urlopen(request, timeout=30) as answer:
        return json.load(answer)


def publish(tag, source):
    _, beta = parse(tag)
    body = {'tag_name': tag, 'name': f'Music Assistant {tag[1:]}', 'body': Path(source).read_text('utf-8'),
            'draft': False, 'prerelease': beta}
    try:
        old = call('GET', f'/releases/tags/{tag}')
    except urllib.error.HTTPError as error:
        if error.code != 404:
            raise
        old = None
    made = call('PATCH', f'/releases/{old["id"]}', body) if old else call('POST', '/releases', body)
    print(made['html_url'])


if __name__ == '__main__':
    {'notes': notes, 'publish': publish}[sys.argv[1]](*sys.argv[2:])
