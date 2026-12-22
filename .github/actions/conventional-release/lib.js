"use strict";

const DEFAULT_TYPES = [
  "feat",
  "fix",
  "docs",
  "style",
  "refactor",
  "perf",
  "test",
  "build",
  "ci",
  "chore",
  "revert",
];

function parseConventionalCommit(message, options = {}) {
  const allowedTypes = options.allowedTypes || DEFAULT_TYPES;
  const scopesRequired = options.scopesRequired === true;
  const breakingChanges = options.breakingChanges !== false;
  const lines = String(message).replace(/\r\n/g, "\n").split("\n");
  const header = lines[0] || "";
  const match = /^([a-z][a-z0-9-]*)(?:\(([^()\r\n]+)\))?(!)?: (.+)$/.exec(header);
  if (!match) {
    return { valid: false, error: "Use type(scope)!: description (scope and ! are optional)." };
  }

  const [, type, scope, breakingMarker, description] = match;
  if (!description.trim()) {
    return { valid: false, error: "The commit description must not be empty." };
  }
  if (!allowedTypes.includes(type)) {
    return {
      valid: false,
      error: `Type "${type}" is not allowed. Allowed types: ${allowedTypes.join(", ")}.`,
    };
  }
  if (scopesRequired && !scope) {
    return { valid: false, error: "A scope is required, for example feat(auth): add login." };
  }

  const breakingFooter = lines.some((line) => /^BREAKING CHANGE:\s*\S/.test(line));
  const breaking = Boolean(breakingMarker || breakingFooter);
  if (breaking && !breakingChanges) {
    return { valid: false, error: "Breaking changes are disabled by configuration." };
  }

  return {
    valid: true,
    type,
    scope: scope || "",
    description,
    breaking,
  };
}

function readActionInput(environment, name, fallback = "") {
  const direct = environment[`INPUT_${name.toUpperCase()}`];
  const normalized = environment[`INPUT_${name.replace(/-/g, "_").toUpperCase()}`];
  const value = direct === undefined ? normalized : direct;
  return value === undefined || value === "" ? fallback : value;
}

function getInvalidPullRequestCommits(commits, options = {}) {
  const failures = [];
  for (const commit of commits) {
    if (Array.isArray(commit.parents) && commit.parents.length > 1) continue;

    const message = commit.commit && commit.commit.message;
    const parsed = parseConventionalCommit(message, options);
    if (!parsed.valid) {
      failures.push({
        sha: commit.sha,
        header: (message || "").split(/\r?\n/)[0],
        error: parsed.error,
      });
    }
  }
  return failures;
}

function parseReleaseCommits(commits, options = {}) {
  const parsedCommits = [];
  const invalidCommits = [];
  for (const commit of commits) {
    const parsed = parseConventionalCommit(commit.message, options);
    if (parsed.valid) {
      parsedCommits.push({ ...commit, parsed });
    } else {
      invalidCommits.push({
        sha: commit.sha,
        subject: commit.subject || (commit.message || "").split(/\r?\n/)[0],
        error: parsed.error,
      });
    }
  }
  return { parsedCommits, invalidCommits };
}

function parseVersion(version) {
  const match =
    /^(0|[1-9]\d*)\.(0|[1-9]\d*)\.(0|[1-9]\d*)(?:-([0-9A-Za-z.-]+))?(?:\+([0-9A-Za-z.-]+))?$/.exec(
      version,
    );
  if (!match) {
    throw new Error(`Invalid semantic version: ${version}`);
  }
  const prereleaseParts = match[4] ? match[4].split(".") : [];
  const buildParts = match[5] ? match[5].split(".") : [];
  if (
    prereleaseParts.some((part) => !part || (/^\d+$/.test(part) && part.length > 1 && part.startsWith("0"))) ||
    buildParts.some((part) => !part)
  ) {
    throw new Error(`Invalid semantic version: ${version}`);
  }

  return {
    major: Number(match[1]),
    minor: Number(match[2]),
    patch: Number(match[3]),
    prerelease: match[4] || "",
  };
}

function comparePrerelease(left, right) {
  if (!left && !right) return 0;
  if (!left) return 1;
  if (!right) return -1;

  const leftParts = left.split(".");
  const rightParts = right.split(".");
  for (let index = 0; index < Math.max(leftParts.length, rightParts.length); index += 1) {
    if (leftParts[index] === undefined) return -1;
    if (rightParts[index] === undefined) return 1;
    if (leftParts[index] === rightParts[index]) continue;

    const leftNumeric = /^\d+$/.test(leftParts[index]);
    const rightNumeric = /^\d+$/.test(rightParts[index]);
    if (leftNumeric && rightNumeric) {
      return Number(leftParts[index]) < Number(rightParts[index]) ? -1 : 1;
    }
    if (leftNumeric !== rightNumeric) return leftNumeric ? -1 : 1;
    return leftParts[index] < rightParts[index] ? -1 : 1;
  }
  return 0;
}

function compareVersions(leftVersion, rightVersion) {
  const left = parseVersion(leftVersion);
  const right = parseVersion(rightVersion);
  for (const component of ["major", "minor", "patch"]) {
    if (left[component] !== right[component]) {
      return left[component] < right[component] ? -1 : 1;
    }
  }
  return comparePrerelease(left.prerelease, right.prerelease);
}

function calculateBump(commits) {
  const rank = { none: 0, patch: 1, minor: 2, major: 3 };
  let bump = "none";
  for (const commit of commits) {
    const parsed = commit.parsed || parseConventionalCommit(commit.message);
    if (!parsed.valid) {
      throw new Error(`Invalid release commit ${commit.sha || ""}: ${parsed.error}`);
    }

    const next =
      parsed.breaking ? "major" : parsed.type === "feat" ? "minor" : ["fix", "perf"].includes(parsed.type) ? "patch" : "none";
    if (rank[next] > rank[bump]) bump = next;
  }
  return bump;
}

function incrementVersion(version, bump) {
  const parsed = parseVersion(version);
  if (bump === "major") return `${parsed.major + 1}.0.0`;
  if (bump === "minor") return `${parsed.major}.${parsed.minor + 1}.0`;
  if (bump === "patch") return `${parsed.major}.${parsed.minor}.${parsed.patch + 1}`;
  if (bump === "none") return `${parsed.major}.${parsed.minor}.${parsed.patch}`;
  throw new Error(`Unknown version bump: ${bump}`);
}

function escapeMarkdown(value) {
  return String(value).replace(/([\\`*_{}[\]<>#+\-.!|])/g, "\\$1");
}

function buildChangelog(version, date, commits, pullRequests = new Map(), tagPrefix = "v") {
  const sections = new Map([
    ["Breaking Changes", []],
    ["Features", []],
    ["Bug Fixes", []],
    ["Performance", []],
    ["Other Changes", []],
  ]);
  const excludedTypes = new Set(["docs", "chore", "test", "refactor", "ci"]);

  for (const commit of commits) {
    const parsed = commit.parsed || parseConventionalCommit(commit.message);
    if (!parsed.valid) {
      throw new Error(`Invalid release commit ${commit.sha || ""}: ${parsed.error}`);
    }
    if (excludedTypes.has(parsed.type)) continue;

    const pullRequest = pullRequests.get(commit.sha);
    const reference = pullRequest
      ? ` ([#${pullRequest.number}](${pullRequest.html_url}))`
      : "";
    const shortSha = commit.sha ? commit.sha.slice(0, 7) : "";
    const shaReference = commit.sha
      ? commit.repository
        ? ` ([\`${shortSha}\`](https://github.com/${commit.repository}/commit/${commit.sha}))`
        : ` (\`${shortSha}\`)`
      : "";
    const detail = `- ${escapeMarkdown(parsed.description)}${reference}${shaReference}`;

    if (parsed.breaking) sections.get("Breaking Changes").push(detail);
    if (parsed.type === "feat") sections.get("Features").push(detail);
    else if (parsed.type === "fix") sections.get("Bug Fixes").push(detail);
    else if (parsed.type === "perf") sections.get("Performance").push(detail);
    else if (!parsed.breaking) sections.get("Other Changes").push(detail);
  }

  const output = [`# ${tagPrefix}${version}`, "", `Released: ${date}`];
  for (const [heading, entries] of sections) {
    if (entries.length) output.push("", `## ${heading}`, "", ...entries);
  }
  return `${output.join("\n")}\n`;
}

function parseGitLog(output) {
  return output
    .split("\x1e")
    .filter((record) => record.trim())
    .map((record) => {
      const [sha, subject, body, parents] = record.replace(/^\n+|\n+$/g, "").split("\x00");
      return {
        sha,
        subject,
        body: body || "",
        parents: (parents || "").trim().split(/\s+/).filter(Boolean),
        message: body ? `${subject}\n\n${body}` : subject,
      };
    });
}

module.exports = {
  DEFAULT_TYPES,
  buildChangelog,
  calculateBump,
  compareVersions,
  getInvalidPullRequestCommits,
  incrementVersion,
  parseConventionalCommit,
  parseGitLog,
  parseReleaseCommits,
  parseVersion,
  readActionInput,
};
