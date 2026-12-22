"use strict";

const test = require("node:test");
const assert = require("node:assert/strict");
const {
  buildChangelog,
  calculateBump,
  compareVersions,
  getInvalidPullRequestCommits,
  incrementVersion,
  parseConventionalCommit,
  parseGitLog,
  parseReleaseCommits,
  readActionInput,
} = require("./lib");

test("parses supported Conventional Commit forms and breaking footers", () => {
  assert.equal(parseConventionalCommit("feat: add authentication").valid, true);
  assert.equal(parseConventionalCommit("fix(api): resolve timeout").valid, true);
  assert.equal(parseConventionalCommit("feat:   ").valid, false);
  assert.equal(parseConventionalCommit("feat(ui)!: redesign dashboard").breaking, true);
  assert.equal(
    parseConventionalCommit("fix: change response\n\nBREAKING CHANGE: clients must migrate").breaking,
    true,
  );
});

test("rejects malformed, disallowed, and incorrectly scoped commits", () => {
  assert.equal(parseConventionalCommit("Update README").valid, false);
  assert.equal(parseConventionalCommit("added login").valid, false);
  assert.equal(parseConventionalCommit("unknown: do something").valid, false);
  assert.equal(
    parseConventionalCommit("feat: add login", { scopesRequired: true }).valid,
    false,
  );
  assert.equal(
    parseConventionalCommit("feat!: redesign API", { breakingChanges: false }).valid,
    false,
  );
});

test("validates pull request commits and ignores merge commits", () => {
  const failures = getInvalidPullRequestCommits([
    {
      sha: "abcdef0",
      commit: { message: "feat(client): add controls" },
      parents: [{ sha: "parent-a" }],
    },
    {
      sha: "1234567",
      commit: { message: "Merge branch 'main' into feature" },
      parents: [{ sha: "parent-a" }, { sha: "parent-b" }],
    },
  ]);
  assert.deepEqual(failures, []);

  const invalid = getInvalidPullRequestCommits([
    {
      sha: "7654321",
      commit: { message: "Update client" },
      parents: [{ sha: "parent-a" }],
    },
  ]);
  assert.equal(invalid.length, 1);
  assert.equal(invalid[0].header, "Update client");
});

test("ignores legacy commit headers in release calculation", () => {
  const result = parseReleaseCommits([
    {
      sha: "legacy01",
      subject: "Add old feature",
      message: "Add old feature",
    },
    {
      sha: "fix00001",
      subject: "fix: resolve launch timeout",
      message: "fix: resolve launch timeout",
    },
  ]);
  assert.equal(result.invalidCommits.length, 1);
  assert.equal(result.invalidCommits[0].subject, "Add old feature");
  assert.equal(result.parsedCommits.length, 1);
  assert.equal(calculateBump(result.parsedCommits), "patch");
});

test("reads action inputs with either hyphenated or normalized environment names", () => {
  assert.equal(
    readActionInput({ "INPUT_PULL-REQUEST-NUMBER": "16" }, "pull-request-number"),
    "16",
  );
  assert.equal(
    readActionInput({ INPUT_PULL_REQUEST_NUMBER: "17" }, "pull-request-number"),
    "17",
  );
  assert.equal(readActionInput({}, "release-branch", "main"), "main");
});

test("selects the highest semantic version bump", () => {
  const commits = ["fix: resolve issue", "feat: add dashboard", "docs: update guide"].map(
    (message) => ({ message }),
  );
  assert.equal(calculateBump(commits), "minor");
  assert.equal(calculateBump([{ message: "fix!: change contract" }]), "major");
  assert.equal(calculateBump([{ message: "perf: reduce allocations" }]), "patch");
  assert.equal(calculateBump([{ message: "docs: update guide" }]), "none");
});

test("increments versions and compares prereleases", () => {
  assert.equal(incrementVersion("1.2.3", "major"), "2.0.0");
  assert.equal(incrementVersion("1.2.3", "minor"), "1.3.0");
  assert.equal(incrementVersion("1.2.3", "patch"), "1.2.4");
  assert.equal(compareVersions("2.0.0", "1.9.9"), 1);
  assert.equal(compareVersions("1.0.0", "1.0.0-rc.2"), 1);
  assert.equal(compareVersions("1.0.0-rc.2", "1.0.0-rc.10"), -1);
  assert.throws(() => compareVersions("1.0.0-rc.01", "1.0.0"), /Invalid semantic version/);
});

test("release notes group relevant changes and omit routine types", () => {
  const commits = [
    { sha: "abcdef0123456789", message: "feat: add dashboard", parsed: parseConventionalCommit("feat: add dashboard") },
    { sha: "1234567890abcdef", message: "fix: resolve login", parsed: parseConventionalCommit("fix: resolve login") },
    { sha: "fedcba9876543210", message: "docs: update guide", parsed: parseConventionalCommit("docs: update guide") },
  ];
  const notes = buildChangelog("1.2.0", "2026-01-02", commits, new Map([
    ["abcdef0123456789", { number: 12, html_url: "https://github.com/example/repo/pull/12" }],
  ]));
  assert.match(notes, /^# v1\.2\.0/m);
  assert.match(notes, /## Features/);
  assert.match(notes, /## Bug Fixes/);
  assert.match(notes, /#12/);
  assert.doesNotMatch(notes, /update guide/);
});

test("release notes identify breaking changes and honor tag prefixes", () => {
  const message = "feat(api)!: replace response format";
  const notes = buildChangelog(
    "2.0.0",
    "2026-03-04",
    [{ sha: "abcdef0123456789", message, parsed: parseConventionalCommit(message) }],
    new Map(),
    "release-",
  );
  assert.match(notes, /^# release-2\.0\.0/m);
  assert.match(notes, /## Breaking Changes/);
});

test("parses git log records with parents and message bodies", () => {
  const commits = parseGitLog(
    "abcdef0123456789\x00feat: add feature\x00body text\x00parent-sha\x1e" +
      "1234567890abcdef\x00Merge pull request\x00\x00parent-one parent-two\x1e",
  );
  assert.equal(commits.length, 2);
  assert.equal(commits[0].body, "body text");
  assert.equal(commits[1].parents.length, 2);
});
