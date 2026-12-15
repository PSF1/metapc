#!/usr/bin/env python3
"""The README's badges: shields.io endpoint files on the "badges" branch.

  python3 tools/ci_badges.py tests OUTDIR
      One badge per platform of this Build run (GITHUB_RUN_ID): passing when
      its job (build, unit tests, package, machine tests) succeeded, failing
      when it failed; a cancelled job leaves its badge as it was. Reads the
      run's jobs with the GitHub API (GITHUB_TOKEN, GITHUB_REPOSITORY).

  python3 tools/ci_badges.py publish DIR
      Commits DIR's files to the badges branch (made if missing) and pushes
      them; another workflow pushing at the same time is retried. BADGES_REMOTE
      replaces the repository (a local one, to try it).

The badge of the test coverage is written by tools/coverage_areas.py --badge.

Copyright (C) 2026 Pedro A. Pelaez
Licensed under the GNU General Public License, version 2 (see COPYING).
"""
import json
import os
import shutil
import subprocess
import sys
import tempfile
import time
import urllib.request

# a job's name starts with its platform: "Linux x86_64 (AppImage, ...)"
PLATFORMS = ["Linux x86_64", "Linux aarch64", "Windows x64", "Windows arm64", "macOS arm64"]
BRANCH = "badges"


def slug(platform):
    return platform.lower().replace(" ", "-")


def api(path):
    req = urllib.request.Request(f"https://api.github.com/repos/{os.environ['GITHUB_REPOSITORY']}{path}",
                                 headers={"Authorization": f"Bearer {os.environ['GITHUB_TOKEN']}",
                                          "Accept": "application/vnd.github+json"})
    with urllib.request.urlopen(req, timeout=60) as r:
        return json.load(r)


def badge(conclusion):
    if conclusion == "success":
        return "passing", "brightgreen"
    if conclusion in ("failure", "timed_out"):
        return "failing", "red"
    return None, None  # cancelled (a newer push), skipped: the last result stays


def tests(out):
    os.makedirs(out, exist_ok=True)
    jobs = api(f"/actions/runs/{os.environ['GITHUB_RUN_ID']}/jobs?per_page=100")["jobs"]
    for platform in PLATFORMS:
        job = next((j for j in jobs if j["name"] == platform or j["name"].startswith(platform + " ")), None)
        if job is None:
            print(f"{platform}: no job in this run")
            continue
        message, color = badge(job["conclusion"])
        print(f"{platform}: {message or job['conclusion'] + ', badge left as it was'}")
        if message is None:
            continue
        with open(os.path.join(out, f"tests-{slug(platform)}.json"), "w", encoding="utf-8") as f:
            json.dump({"schemaVersion": 1, "label": platform, "message": message, "color": color,
                       "cacheSeconds": 300}, f)
            f.write("\n")
    return 0


def git(*args, cwd=None, check=True):
    return subprocess.run(["git", *args], cwd=cwd, check=check)


def publish(src):
    url = os.environ.get("BADGES_REMOTE") or \
        f"https://x-access-token:{os.environ['GITHUB_TOKEN']}@github.com/{os.environ['GITHUB_REPOSITORY']}.git"
    for attempt in range(5):
        work = tempfile.mkdtemp(prefix="badges-")
        try:
            if git("clone", "-q", "--depth", "1", "--branch", BRANCH, url, work, check=False).returncode != 0:
                git("init", "-q", work)
                git("checkout", "-q", "--orphan", BRANCH, cwd=work)
                git("remote", "add", "origin", url, cwd=work)
            for name in os.listdir(src):
                shutil.copy(os.path.join(src, name), os.path.join(work, name))
            git("add", "-A", cwd=work)
            if git("diff", "--cached", "--quiet", cwd=work, check=False).returncode == 0:
                print("badges: unchanged")
                return 0
            git("-c", "user.name=github-actions[bot]", "-c", "user.email=github-actions[bot]@users.noreply.github.com",
                "commit", "-q", "-m", f"Badges of run {os.environ.get('GITHUB_RUN_ID', '?')}", cwd=work)
            if git("push", "-q", "origin", f"HEAD:{BRANCH}", cwd=work, check=False).returncode == 0:
                print("badges: published")
                return 0
        finally:
            shutil.rmtree(work, ignore_errors=True)
        time.sleep(5 * (attempt + 1))
    print("badges: could not push")
    return 1


def main():
    if len(sys.argv) == 3 and sys.argv[1] == "tests":
        return tests(sys.argv[2])
    if len(sys.argv) == 3 and sys.argv[1] == "publish":
        return publish(sys.argv[2])
    print(__doc__)
    return 2


if __name__ == "__main__":
    sys.exit(main())
