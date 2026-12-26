#!/usr/bin/env python3
"""The release job of .github/workflows/build.yml: what it publishes, and what it must leave alone.

Runs the job's own scripts, taken out of the workflow, with a stand-in for `gh` that keeps the
repository's tags and releases in a file. Nothing leaves the machine."""
import json
import os
import re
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
    if known and "assets" in args:
        end(0, "".join(name + "\n" for name in releases[args[2]]["files"]))
    end(0 if known else 1, str(releases[args[2]].get("draft", False)).lower() + "\n" if known and "--jq" in args else "")
if args[0] == "api" and "--method" not in args:
    found = re.fullmatch(r"repos/o/r/(git/ref|commits|commits/refs)/tags/(.+)", args[1])
    commit = tags.get(found[2])
    if found[1] == "commits" and found[2] in repo.get("annotated", []):  # GitHub does not find these so
        commit = None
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
    marks = [arg for arg in args if arg.startswith(("--latest", "--prerelease"))]
    assert len(marks) == 1, args
    releases[args[2]] = {"notes": notes, "files": {os.path.basename(args[3]): open(args[3]).read()}, "mark": marks[0]}
    end(0)
if args[:2] == ["release", "upload"]:
    files, name = releases[args[2]]["files"], os.path.basename(args[3])
    if name in files and "--clobber" not in args:
        end(1, err="asset under the same name already exists: [%%s]" %% name)
    files[name] = open(args[3]).read()
    end(0)
if args[:2] == ["release", "edit"] and args[3:] == ["--prerelease"]:
    if repo.get("no_edit"):
        end(1, err="HTTP 502")
    releases[args[2]]["mark"] = args[3]
    end(0)
if args[:4] == ["release", "list", "--exclude-drafts", "--exclude-pre-releases"] and option("--jq") == ".[].tagName":
    if repo.get("no_list"):
        end(1, err="HTTP 502")
    end(0, "".join(tag + "\n" for tag, release in releases.items() if release.get("mark") != "--prerelease"))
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

    def test_the_zip_is_the_one_that_the_build_job_checked(self):
        """By its ID: whatever else is uploaded under the same name has another one."""
        build, release = (WORKFLOW.split(f"\n  {name}:\n", 1)[1] for name in ("build", "release"))
        self.assertIn("    outputs:\n      artifact: ${{ steps.upload.outputs.artifact-id }}\n    steps:\n", build)
        self.assertRegex(build, r"- uses: actions/upload-artifact@[0-9a-f]{40} # v\S+\n        id: upload\n")
        download = release.split("      - uses: actions/download-artifact@", 1)[1].split("\n      - ", 1)[0]
        self.assertIn("          artifact-ids: ${{ needs.build.outputs.artifact }}\n", download)
        self.assertNotRegex(download, r"(?m)^          (name|pattern|digest-mismatch):")
        # And the build job tries it, on every pull request.
        tried = build.split("\n  sanitizers:\n", 1)[0].split("        id: upload\n", 1)[1]
        self.assertIn("          artifact-ids: ${{ steps.upload.outputs.artifact-id }}\n          path: downloaded\n"
                      "      - run: cmp dist/.utilities.zip downloaded/.utilities.zip\n", tried)

    def test_release_waits_for_the_build_and_the_sanitizers(self):
        self.assertIn("    needs: [build, sanitizers]\n", WORKFLOW.split("\n  release:\n", 1)[1])
        self.assertRegex(WORKFLOW, r'make check CFLAGS="[^"]*-fsanitize=address,undefined -fno-sanitize-recover=all"')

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
                # Published without its ZIP, it would pass for a finished release in every later run.
                self.assertIn("::error::Release v2.0.0 is a draft, which nobody gets. If its ZIP is there and whole, publish it. "
                              "If not, delete it and run this again.\n", self.log)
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

    def test_a_tag_that_was_moved_during_the_build_is_left_to_its_new_commit(self):
        self.repo["tags"]["v2.1.0"] = ELSEWHERE
        self.assertFalse(self.run_job("refs/tags/v2.1.0"))
        self.assertIn(f"::error::Tag v2.1.0 is on commit {ELSEWHERE} by now", self.log)
        self.assertEqual(list(self.repo["releases"]), ["v2.0.0"])
        self.repo["tags"]["v2.1.0"] = HERE  # the run of the new commit
        self.assertTrue(self.run_job("refs/tags/v2.1.0"), self.log)
        self.assertEqual(self.file("v2.1.0"), "this build")

    def test_a_tag_with_a_message_of_its_own_is_published(self):
        tag = "v2.1.0-beta.1"  # git tag -a, as v1.4.0-beta.1
        self.repo["tags"][tag] = HERE
        self.repo["annotated"] = [tag]
        self.assertTrue(self.run_job("refs/tags/" + tag), self.log)
        self.assertEqual(self.file(tag), "this build")

    def test_a_tag_that_was_deleted_during_the_build_publishes_nothing(self):
        self.assertFalse(self.run_job("refs/tags/v2.1.0"))
        self.assertEqual(list(self.repo["releases"]), ["v2.0.0"])

    def test_release_written_by_hand_gets_its_file(self):
        self.repo.update(tags={"v2.0.0": HERE}, releases={"v2.0.0": self.release(None)})
        self.assertTrue(self.run_job("refs/tags/v2.0.0"), self.log)
        self.assertEqual(self.file(), "this build")

    def test_a_release_with_another_zip_does_not_get_a_second_one(self):
        # Q2 Pod installs the first ZIP of a release, whatever its name is.
        for name in ("mine.zip", "q2-utilities-v2.0.0-fixed.zip"):
            with self.subTest(name=name):
                self.repo.update(tags={"v2.0.0": HERE}, releases={"v2.0.0": {"notes": "", "files": {name: "never checked"}}})
                self.assertFalse(self.run_job("refs/tags/v2.0.0"))
                self.assertIn("::error::A ZIP already exists in release v2.0.0.", self.log)
                self.assertEqual(self.repo["releases"]["v2.0.0"]["files"], {name: "never checked"})

    def test_a_release_with_other_files_gets_its_zip(self):
        self.repo.update(tags={"v2.0.0": HERE}, releases={"v2.0.0": {"notes": "", "files": {"photo.png": "x", "mine.zip.txt": "y"}}})
        self.assertTrue(self.run_job("refs/tags/v2.0.0"), self.log)
        self.assertEqual(self.file(), "this build")

    def test_beta_made_by_hand_is_marked_before_it_gets_its_file(self):
        tag = "v2.1.0-beta.1"
        self.repo["tags"][tag] = HERE
        self.repo["releases"][tag] = {**self.release(None, tag), "mark": "--latest"}  # the box was not ticked
        self.repo["no_edit"] = True
        self.assertFalse(self.run_job("refs/tags/" + tag))
        self.assertIsNone(self.file(tag))
        self.repo["no_edit"] = False
        self.assertTrue(self.run_job("refs/tags/" + tag), self.log)
        self.assertEqual((self.file(tag), self.repo["releases"][tag]["mark"]), ("this build", "--prerelease"))

    def test_finished_version_made_by_hand_keeps_its_mark(self):
        # An older one that somebody marks Latest is a step back on purpose.
        self.repo["tags"]["v1.9.1"] = HERE
        self.repo["releases"]["v1.9.1"] = {**self.release(None, "v1.9.1"), "mark": "--latest"}
        self.assertTrue(self.run_job("refs/tags/v1.9.1"), self.log)
        self.assertEqual((self.file("v1.9.1"), self.repo["releases"]["v1.9.1"]["mark"]), ("this build", "--latest"))
        self.assertFalse([call for call in self.repo["calls"] if call.startswith("release edit")])

    def test_pushed_tag_does_not_replace_a_published_file(self):
        self.repo["tags"]["v2.0.0"] = HERE  # the tag was moved, or its run was started again
        self.assertFalse(self.run_job("refs/tags/v2.0.0"))
        self.assertIn("already exists", self.log)
        self.assertEqual(self.file(), "published")

    def test_only_the_highest_version_is_marked_latest(self):
        # Q2 Pod offers what is Latest as an update, whatever is installed.
        for published, tag, mark in (
                (["v2.0.0"], "v2.0.1", "--latest"),
                (["v2.0.9"], "v2.0.10", "--latest"),  # by number, not by letter
                (["v2.0.10", "v2.0.9"], "v2.0.11", "--latest"),
                ([], "v1.0.0", "--latest"),  # a copy of the repository without any release
                (["1.2.0", "0.1"], "v1.0.0", "--latest"),  # the first ones had no v
                (["v2.0.0", "v2.1.0-beta.1"], "v2.1.0", "--latest"),  # a beta that nobody marked as one
                (["v2.1.0", "v2.2.0-beta.1"], "v2.0.9", "--latest=false"),
                (["v2.0.0"], "v1.9.1", "--latest=false"),  # a fix for an older line, or a late run
                (["v2.0.10"], "v2.0.9", "--latest=false"),
                (["v2.0.0"], "v2.1.0-beta.1", "--prerelease"),
                (["v2.0.0"], "v2.1", "--prerelease")):
            with self.subTest(published=published, tag=tag):
                self.repo.update(tags={tag: HERE}, releases={old: self.release("published", old) for old in published})
                self.assertTrue(self.run_job("refs/tags/" + tag), self.log)
                self.assertEqual(self.repo["releases"][tag]["mark"], mark)
                self.assertEqual(self.file(tag), "this build")

    def test_a_beta_does_not_hold_back_the_next_version(self):
        self.repo["tags"]["v2.1.0-beta.1"] = HERE
        (self.dir / "docs/releases/v2.1.0-beta.1.md").write_text("Please try")
        self.assertTrue(self.run_job("refs/tags/v2.1.0-beta.1"), self.log)
        beta = self.repo["releases"]["v2.1.0-beta.1"]
        self.assertEqual((beta["mark"], beta["notes"]), ("--prerelease", "Please try"))
        self.version("2.0.1")
        self.assertTrue(self.run_job(), self.log)
        self.assertEqual(self.repo["releases"]["v2.0.1"]["mark"], "--latest")

    def test_nothing_is_published_while_the_other_releases_are_unknown(self):
        self.version("2.1.0")
        self.repo["no_list"] = True
        self.assertFalse(self.run_job())
        self.assertEqual(list(self.repo["releases"]), ["v2.0.0"])
        self.repo["no_list"] = False  # run again
        self.assertTrue(self.run_job(), self.log)
        self.assertEqual(self.repo["releases"]["v2.1.0"]["mark"], "--latest")

    def test_unusable_version_stops_the_job(self):
        for text in ("", "2.1", "v2.1.0", "2.1.0-beta", "2.1.0; true"):
            with self.subTest(version=text):
                self.version(text)
                self.assertFalse(self.run_job())
                self.assertEqual(self.repo["calls"], [])


class BuildJob(unittest.TestCase):
    """The job whose ZIP is released runs nothing that was downloaded without a checksum or a signature."""
    jobs = dict(re.findall(r"^  ([\w-]+):\n((?:    .*\n|\s*\n|  #.*\n)+)", WORKFLOW.split("\njobs:\n", 1)[1] + "\n", re.M))

    def test_no_python_package_is_installed_where_the_zip_is_built(self):
        self.assertEqual([name for name, job in self.jobs.items() if "upload-artifact@" in job], ["build"])
        self.assertNotRegex(self.jobs["build"], r"\bpip3?\b|\bvenv\b|python3-venv")
        self.assertIn("\n    cache-mode: none\n", self.jobs["calendar-helper"])

    def test_the_helper_is_tested_before_and_stops_the_build(self):
        self.assertRegex(self.jobs["calendar-helper"], r'pip" install -r tools/calendar_helper/requirements\.txt')
        # All that need Flask and requests only: test_calendar_with_helper.py takes the compiled app as well.
        self.assertIn('          for test in tests/test_calendar_helper.py tests/test_pairing_*.py tests/test_token_*.py; do\n'
                      '            "$RUNNER_TEMP/helper/bin/python" "$test"\n          done\n', self.jobs["calendar-helper"])
        self.assertIn("    needs: calendar-helper\n", self.jobs["build"])


class Rights(unittest.TestCase):
    """What the workflows may do to the repository. A pull request's run is started by its own files."""

    def test_two_jobs_can_write_and_only_for_main_or_a_version_tag(self):
        writers = {}
        for path in (ROOT / ".github/workflows").glob("*.y*ml"):
            with self.subTest(workflow=path.name):
                head, jobs = path.read_text(encoding="utf-8").split("\njobs:\n", 1)
                self.assertRegex(head + "\n", r"\npermissions:\n  contents: read\n(?! )")
                self.assertNotRegex(head, "pull_request_target|workflow_run")  # they run with main's rights
            for name, job in re.findall(r"^  ([\w-]+):\n((?:    .*\n|\s*\n|  #.*\n)+)", jobs + "\n", re.M):
                if "permissions:" in job:
                    rights = re.search(r"^    permissions:\n((?:      .*\n)+)", job, re.M)
                    writers[f"{path.name} {name}"] = (rights and rights[1].split(), re.findall(r"^    if: (.*)", job, re.M))
        self.assertEqual(writers, {
            "build.yml release": (["contents:", "write"], ["startsWith(github.ref, 'refs/tags/v') || (github.event_name == 'push' && github.ref == 'refs/heads/main')"]),
            "readme-screenshots.yml publish": (["contents:", "write"], ["github.ref == 'refs/heads/main'"])})

    def test_foreign_actions_are_named_by_commit(self):
        # A tag can be moved to other code, and it would run at once where the release is built.
        for path in (ROOT / ".github/workflows").glob("*.y*ml"):
            for action in re.findall(r"\buses: *(\S+)", path.read_text(encoding="utf-8")):
                with self.subTest(workflow=path.name, action=action):
                    self.assertRegex(action, r"@[0-9a-f]{40}\Z")


if __name__ == "__main__":
    unittest.main()
