#!/usr/bin/env python3
"""The release job of .github/workflows/build.yml: what it publishes, and what it must leave alone.

Runs the job's own scripts, taken out of the workflow, with a stand-in for `gh` that keeps the
repository's tags and releases in a file. Nothing leaves the machine."""
import json
import os
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
WORKFLOW = (ROOT / ".github/workflows/build.yml").read_text(encoding="utf-8")
HERE, ELSEWHERE = "a" * 40, "b" * 40  # the commit of this run, and another

GH = r'''#!%s
import json, os, re, sys
path = os.environ["FAKE_GH"]
repo = json.load(open(path))
args = sys.argv[1:]
def end(code, out="", err=""):
    json.dump(repo, open(path, "w"))
    print(out, end="")
    print(err, end="", file=sys.stderr)
    sys.exit(code)
def option(name):
    return args[args.index(name) + 1]
repo["calls"].append(" ".join(args))
tags, releases = repo["tags"], repo["releases"]
if repo["down"] and args[:2] == ["release", "view"]:  # GitHub does not answer, this many times
    repo["down"] -= 1
    end(1, err="HTTP 502")
if args[:2] == ["release", "view"]:
    known = args[2] in releases  # a draft too, as gh does
    end(0 if known else 1, str(releases[args[2]].get("draft", False)).lower() + "\n" if known and "--jq" in args else "")
if args[0] == "api" and "--method" not in args:
    found = re.fullmatch(r"repos/o/r/(git/ref|commits)/tags/(.+)", args[1])
    commit = tags.get(found[2])
    if not commit:
        end(1, '{"message":"No commit found"}', "gh: No commit found (HTTP 422)")  # on stdout, as gh does
    end(0, (commit if "--jq" in args else json.dumps({"object": {"sha": commit}})) + "\n")
if args[:4] == ["api", "--method", "POST", "repos/o/r/git/refs"]:
    fields = dict(args[i + 1].split("=", 1) for i, arg in enumerate(args) if arg == "--field")
    tag = fields["ref"].removeprefix("refs/tags/")
    if tag in tags or repo["taken"]:
        end(1, '{"message":"Reference already exists"}', "gh: Reference already exists (HTTP 422)")
    tags[tag] = fields["sha"]
    end(0, "{}")
if args[:2] == ["release", "create"]:
    assert "--verify-tag" in args and args[2] in tags and args[2] not in releases, args
    notes = open(option("--notes-file")).read() if "--notes-file" in args else "generated"
    assert notes != "generated" or "--generate-notes" in args, args
    releases[args[2]] = {"notes": notes, "files": {os.path.basename(args[3]): open(args[3]).read()}}
    end(0)
if args[:2] == ["release", "upload"]:
    files, name = releases[args[2]]["files"], os.path.basename(args[3])
    if name in files and "--clobber" not in args:
        end(1, err="asset under the same name already exists: [%%s]" %% name)
    files[name] = open(args[3]).read()
    end(0)
sys.exit("unexpected: gh " + " ".join(args))
''' % sys.executable


def script(name):
    """The `run: |` text of the step with this name."""
    step = WORKFLOW.split(f"      - name: {name}\n", 1)[1].split("\n      - ", 1)[0]
    text = step.split("        run: |\n", 1)[1]
    return "".join(line[10:] or "\n" for line in text.splitlines(keepends=True))


class ReleaseJob(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.dir = Path(folder.name)
        (self.dir / "bin").mkdir()
        (self.dir / "bin/gh").write_text(GH)
        (self.dir / "bin/gh").chmod(0o755)
        (self.dir / "dist").mkdir()
        (self.dir / "dist/.utilities.zip").write_text("this build")
        (self.dir / "docs/releases").mkdir(parents=True)
        self.version("2.0.0")
        self.repo = {"tags": {"v2.0.0": ELSEWHERE}, "down": 0, "taken": False, "calls": [],
                     "releases": {"v2.0.0": self.release("published")}}

    def version(self, text):
        (self.dir / "VERSION").write_text(text + "\n")

    def release(self, content, tag="v2.0.0"):
        return {"notes": "", "files": {f"q2-utilities-{tag}.zip": content} if content else {}}

    def run_job(self, ref="refs/heads/main"):
        """Both steps as GitHub runs them (bash -e); True when the job is green."""
        store, output = self.dir / "gh.json", self.dir / "output"
        store.write_text(json.dumps(self.repo))
        output.write_text("")
        env = dict(os.environ, PATH=f"{self.dir / 'bin'}{os.pathsep}{os.environ['PATH']}",
                   FAKE_GH=str(store), GH_TOKEN="none", GH_REPO="o/r", GITHUB_REF=ref,
                   GITHUB_SHA=HERE, GITHUB_OUTPUT=str(output))
        self.log, green = "", True
        for name in ("Identify version and create missing release tag", "Publish validated install ZIP"):
            outputs = dict(line.split("=", 1) for line in output.read_text().splitlines())
            if name.startswith("Publish"):
                if outputs["publish"] != "true":  # the step's `if:`
                    break
                env["RELEASE_TAG"] = outputs["tag"]
            done = subprocess.run(["bash", "-e", "-c", script(name)], cwd=self.dir, env=env, text=True,
                                  stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=60)
            self.log += done.stdout
            if done.returncode:
                green = False
                break
        self.repo = json.loads(store.read_text())
        self.assertNotIn("Traceback", self.log)
        self.assertNotIn("unexpected: gh", self.log)
        return green

    def file(self, tag="v2.0.0"):
        return self.repo["releases"][tag]["files"].get(f"q2-utilities-{tag}.zip")

    def test_steps_are_wired_as_run_here(self):
        self.assertIn("        if: steps.version.outputs.publish == 'true'\n", WORKFLOW)
        self.assertIn("          RELEASE_TAG: ${{ steps.version.outputs.tag }}\n", WORKFLOW)
        self.assertNotIn("${{", script("Publish validated install ZIP"))

    def test_new_version_is_tagged_and_published(self):
        self.version("2.1.0")
        self.assertTrue(self.run_job(), self.log)
        self.assertEqual(self.repo["tags"]["v2.1.0"], HERE)
        self.assertEqual(self.file("v2.1.0"), "this build")
        self.assertEqual(self.repo["releases"]["v2.1.0"]["notes"], "generated")
        self.assertEqual(self.file(), "published")

    def test_written_notes_are_used(self):
        self.version("2.1.0")
        (self.dir / "docs/releases/v2.1.0.md").write_text("What is new")
        self.assertTrue(self.run_job(), self.log)
        self.assertEqual(self.repo["releases"]["v2.1.0"]["notes"], "What is new")

    def test_ordinary_push_publishes_nothing(self):
        before = json.dumps([self.repo["tags"], self.repo["releases"]])
        self.assertTrue(self.run_job(), self.log)
        self.assertEqual(json.dumps([self.repo["tags"], self.repo["releases"]]), before)
        self.assertEqual(self.repo["calls"], ["release view v2.0.0 --json isDraft --jq .isDraft"])

    def test_ordinary_push_while_github_fails_replaces_nothing(self):
        # One failed answer looks like "there is no such release".
        for tag_commit in (ELSEWHERE, HERE):
            with self.subTest(tag_commit=tag_commit):
                self.repo.update(down=1, tags={"v2.0.0": tag_commit})
                self.assertFalse(self.run_job())
                self.assertEqual(self.file(), "published")

    def test_version_tagged_on_another_commit_is_not_published_from_this_one(self):
        self.repo["releases"] = {}
        self.assertFalse(self.run_job())
        self.assertIn(f"::error::Tag v2.0.0 is on commit {ELSEWHERE}", self.log)
        self.assertEqual((self.repo["tags"], self.repo["releases"]), ({"v2.0.0": ELSEWHERE}, {}))

    def test_interrupted_release_is_finished_by_a_rerun(self):
        self.repo.update(tags={"v2.0.0": HERE}, releases={})
        self.assertTrue(self.run_job(), self.log)
        self.assertEqual(self.file(), "this build")

    def test_a_draft_is_not_taken_for_a_release(self):
        # The run before was stopped between making the release and publishing it, or somebody is still writing it.
        for content in ("half", None):
            with self.subTest(content=content):
                draft = dict(self.release(content), draft=True)
                self.repo.update(tags={"v2.0.0": HERE}, releases={"v2.0.0": draft}, calls=[])
                self.assertFalse(self.run_job())
                self.assertIn("::error::Release v2.0.0 is a draft", self.log)
                self.assertEqual(self.repo["releases"], {"v2.0.0": draft})  # it may hold the maintainer's notes
        self.repo.update(releases={}, calls=[])  # deleted, and run again
        self.assertTrue(self.run_job(), self.log)
        self.assertEqual(self.file(), "this build")

    def test_tag_made_by_another_run_meanwhile(self):
        self.version("2.1.0")
        self.repo["taken"] = True
        self.assertFalse(self.run_job())
        self.assertEqual(list(self.repo["releases"]), ["v2.0.0"])

    def test_pushed_tag_is_published(self):
        # Its name does not have to be VERSION: v1.4.0-beta.1 was released from 1.3.1.
        self.repo["tags"]["v2.1.0-beta.1"] = HERE
        self.assertTrue(self.run_job("refs/tags/v2.1.0-beta.1"), self.log)
        self.assertEqual(self.file("v2.1.0-beta.1"), "this build")

    def test_release_written_by_hand_gets_its_file(self):
        self.repo.update(tags={"v2.0.0": HERE}, releases={"v2.0.0": self.release(None)})
        self.assertTrue(self.run_job("refs/tags/v2.0.0"), self.log)
        self.assertEqual(self.file(), "this build")

    def test_pushed_tag_does_not_replace_a_published_file(self):
        self.repo["tags"]["v2.0.0"] = HERE  # the tag was moved, or its run was started again
        self.assertFalse(self.run_job("refs/tags/v2.0.0"))
        self.assertIn("already exists", self.log)
        self.assertEqual(self.file(), "published")

    def test_unusable_version_stops_the_job(self):
        for text in ("", "2.1", "v2.1.0", "2.1.0-beta", "2.1.0; true"):
            with self.subTest(version=text):
                self.version(text)
                self.assertFalse(self.run_job())
                self.assertEqual(self.repo["calls"], [])


if __name__ == "__main__":
    unittest.main()
