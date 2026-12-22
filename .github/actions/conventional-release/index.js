"use strict";

const fs = require("node:fs");
const path = require("node:path");
const os = require("node:os");
const { execFileSync } = require("node:child_process");
const {
  DEFAULT_TYPES,
  buildChangelog,
  calculateBump,
  compareVersions,
  incrementVersion,
  parseConventionalCommit,
  parseGitLog,
  parseVersion,
} = require("./lib");

function parseAllowedApiHosts() {
  const raw = process.env.INPUT_ALLOWED_GITHUB_API_HOSTS || "";
  if (!raw.trim()) return [];
  const hosts = raw.split(",").map((host) => host.trim().toLowerCase()).filter(Boolean);
  if (hosts.some((host) => !/^(?:[a-z0-9-]+\.)*[a-z0-9-]+$/.test(host))) {
    throw new Error('Input "allowed-github-api-hosts" must be a comma-separated list of valid hostnames.');
  }
  return hosts;
}

function resolveApiUrl() {
  const candidate = process.env.GITHUB_API_URL || "https://api.github.com";
  let parsed;
  try {
    parsed = new URL(candidate);
  } catch {
    throw new Error(`Invalid GITHUB_API_URL: ${candidate}`);
  }
  if (parsed.protocol !== "https:") {
    throw new Error("GITHUB_API_URL must use https.");
  }

  const host = parsed.hostname.toLowerCase();
  const allowedHosts = new Set(["api.github.com", ...parseAllowedApiHosts()]);
  if (!allowedHosts.has(host)) {
    throw new Error(
      `GITHUB_API_URL host "${host}" is not allowed. Use api.github.com or configure INPUT_ALLOWED_GITHUB_API_HOSTS.`,
    );
  }

  return parsed.origin.replace(/\/$/, "");
}

const apiUrl = resolveApiUrl();
const repository = process.env.GITHUB_REPOSITORY;
const token = process.env.INPUT_TOKEN;

function input(name, fallback = "") {
  const value = process.env[`INPUT_${name.replace(/-/g, "_").toUpperCase()}`];
  return value === undefined || value === "" ? fallback : value;
}

function booleanInput(name, fallback) {
  const value = input(name, String(fallback)).toLowerCase();
  if (value !== "true" && value !== "false") {
    throw new Error(`Input "${name}" must be true or false.`);
  }
  return value === "true";
}

function allowedTypes() {
  const value = input("allowed-types", DEFAULT_TYPES.join(","));
  const types = value.split(",").map((type) => type.trim()).filter(Boolean);
  if (!types.length || types.some((type) => !/^[a-z][a-z0-9-]*$/.test(type))) {
    throw new Error('Input "allowed-types" must be a comma-separated list of lowercase commit types.');
  }
  return types;
}

function resolveAndValidateOutputFile(outputFile) {
  const resolvedOutput = path.resolve(outputFile);
  const runnerTemp = path.resolve(process.env.RUNNER_TEMP || os.tmpdir());
  const canonicalRunnerTemp = fs.realpathSync.native ? fs.realpathSync.native(runnerTemp) : fs.realpathSync(runnerTemp);
  const canonicalOutput = fs.realpathSync.native ? fs.realpathSync.native(resolvedOutput) : fs.realpathSync(resolvedOutput);
  const rootWithSep = canonicalRunnerTemp.endsWith(path.sep) ? canonicalRunnerTemp : `${canonicalRunnerTemp}${path.sep}`;
  const isWithinRunnerTemp = canonicalOutput.startsWith(rootWithSep);
  const baseName = path.basename(canonicalOutput);
  const looksLikeGitHubOutputFile = /^set_output_[a-f0-9-]+$/i.test(baseName);

  if (!isWithinRunnerTemp || !looksLikeGitHubOutputFile) {
    throw new Error("Invalid GITHUB_OUTPUT path.");
  }

  return canonicalOutput;
}

function writeOutput(name, value) {
  const outputFile = process.env.GITHUB_OUTPUT;
  if (!outputFile) return;
  const validatedOutputFile = resolveAndValidateOutputFile(outputFile);
  let delimiter = `ghadelimiter_${Math.random().toString(36).slice(2)}`;
  while (String(value).includes(delimiter)) delimiter += "x";
  fs.appendFileSync(validatedOutputFile, `${name}<<${delimiter}\n${value}\n${delimiter}\n`);
}

function runGit(args) {
  return execFileSync("git", args, { encoding: "utf8", stdio: ["ignore", "pipe", "pipe"] }).trim();
}

function requireApiConfig() {
  if (!repository || !token) throw new Error("GITHUB_REPOSITORY and the token input are required.");
}

async function requestApi(route, options = {}) {
  const { allowNotFound, ...fetchOptions } = options;
  const response = await fetch(`${apiUrl}${route}`, {
    ...fetchOptions,
    headers: {
      Accept: "application/vnd.github+json",
      Authorization: `Bearer ${token}`,
      "X-GitHub-Api-Version": "2022-11-28",
      ...(options.headers || {}),
    },
  });
  if (allowNotFound && response.status === 404) return null;
  const body = await response.text();
  if (!response.ok) {
    throw new Error(`GitHub API ${options.method || "GET"} ${route} failed (${response.status}): ${body}`);
  }
  return body ? JSON.parse(body) : {};
}

async function listPullRequestCommits(number) {
  const commits = [];
  for (let page = 1; ; page += 1) {
    const batch = await requestApi(
      `/repos/${repository}/pulls/${number}/commits?per_page=100&page=${page}`,
    );
    if (!Array.isArray(batch)) throw new Error("GitHub returned an invalid pull request commits response.");
    commits.push(...batch);
    if (batch.length < 100) return commits;
  }
}

async function validatePullRequest() {
  requireApiConfig();
  const number = input("pull-request-number");
  if (!/^\d+$/.test(number)) throw new Error('Input "pull-request-number" must be a number.');

  const commits = await listPullRequestCommits(number);
  const options = {
    allowedTypes: allowedTypes(),
    scopesRequired: booleanInput("scopes-required", false),
    breakingChanges: booleanInput("breaking-changes", true),
  };
  const failures = [];

  for (const commit of commits) {
    const message = commit.commit && commit.commit.message;
    const parsed = parseConventionalCommit(message, options);
    if (!parsed.valid) {
      failures.push(`- ${commit.sha.slice(0, 7)}: ${JSON.stringify((message || "").split(/\r?\n/)[0])}\n  ${parsed.error}`);
    }
  }

  if (failures.length) {
    throw new Error(
      `Found ${failures.length} invalid commit message(s):\n${failures.join("\n")}\n\n` +
        "Fix each commit message to use type(scope)!: description, for example feat(auth): add login.",
    );
  }
  console.log(`Validated all ${commits.length} commit message(s) in PR #${number}.`);
}

function findLatestVersionTag(targetSha, prefix) {
  const tags = runGit(["tag", "--merged", targetSha])
    .split(/\r?\n/)
    .filter(Boolean);
  const escapedPrefix = prefix.replace(/[.*+?^${}()|[\]\\]/g, "\\$&");
  const versionPattern = new RegExp(`^${escapedPrefix}(.+)$`);
  const candidates = [];
  for (const tag of tags) {
    const match = versionPattern.exec(tag);
    if (!match) continue;
    try {
      parseVersion(match[1]);
      candidates.push({ tag, version: match[1] });
    } catch {
      continue;
    }
  }
  candidates.sort((left, right) => compareVersions(right.version, left.version));
  if (!candidates.length) return null;

  const latest = candidates[0];
  return {
    ...latest,
    sha: runGit(["rev-parse", "--verify", `${latest.tag}^{commit}`]),
  };
}

function getReleaseCommits(targetSha, latestTag) {
  const range = latestTag ? `${latestTag.sha}..${targetSha}` : targetSha;
  const output = execFileSync(
    "git",
    ["log", "--reverse", "--topo-order", "--format=%H%x00%s%x00%b%x00%P%x1e", range],
    { encoding: "utf8", stdio: ["ignore", "pipe", "pipe"] },
  );
  return parseGitLog(output).filter((commit) => commit.parents.length < 2);
}

function verifyReleaseBranch(targetSha) {
  const branch = input("release-branch", "main");
  if (!branch || branch.startsWith("-")) {
    throw new Error('Input "release-branch" must be a valid branch name.');
  }
  const branchSha = runGit([
    "rev-parse",
    "--verify",
    `refs/remotes/origin/${branch}^{commit}`,
  ]);
  try {
    execFileSync("git", ["merge-base", "--is-ancestor", targetSha, branchSha], {
      stdio: "ignore",
    });
  } catch (error) {
    if (error.status === 1) {
      throw new Error(`Target commit ${targetSha} is not on release branch "${branch}".`);
    }
    throw error;
  }
}

async function getPullRequestForCommit(sha) {
  const pullRequests = await requestApi(`/repos/${repository}/commits/${sha}/pulls`);
  if (!Array.isArray(pullRequests)) {
    throw new Error(`GitHub returned an invalid associated pull requests response for ${sha}.`);
  }
  if (!pullRequests.length) return null;
  pullRequests.sort((left, right) => {
    const leftMerged = Date.parse(left.merged_at || "") || 0;
    const rightMerged = Date.parse(right.merged_at || "") || 0;
    return rightMerged - leftMerged;
  });
  return { number: pullRequests[0].number, html_url: pullRequests[0].html_url };
}

async function listReleaseAssets(release) {
  const assets = [];
  for (let page = 1; ; page += 1) {
    const batch = await requestApi(
      `/repos/${repository}/releases/${release.id}/assets?per_page=100&page=${page}`,
    );
    if (!Array.isArray(batch)) throw new Error(`Invalid assets response for release ${release.tag_name}.`);
    assets.push(...batch);
    if (batch.length < 100) return assets;
  }
}

async function prepareRelease() {
  requireApiConfig();
  const targetSha = input("target-sha");
  if (!/^[0-9a-f]{40}$/i.test(targetSha)) throw new Error('Input "target-sha" must be a full commit SHA.');
  verifyReleaseBranch(targetSha);

  const initialVersion = input("initial-version", "1.0.0");
  parseVersion(initialVersion);
  const latestTag = findLatestVersionTag(targetSha, input("tag-prefix", "v"));
  const baseline = latestTag ? latestTag.version : initialVersion;
  const commits = getReleaseCommits(targetSha, latestTag);
  const parsedCommits = [];
  const invalidCommits = [];

  const options = {
    allowedTypes: allowedTypes(),
    scopesRequired: booleanInput("scopes-required", false),
    breakingChanges: booleanInput("breaking-changes", true),
  };
  for (const commit of commits) {
    const parsed = parseConventionalCommit(commit.message, options);
    if (!parsed.valid) {
      invalidCommits.push(`${commit.sha.slice(0, 7)} ${JSON.stringify(commit.subject)}: ${parsed.error}`);
    } else {
      parsedCommits.push({ ...commit, parsed });
    }
  }
  if (invalidCommits.length) {
    throw new Error(`Invalid commit(s) since the previous release tag:\n- ${invalidCommits.join("\n- ")}`);
  }

  const bump = calculateBump(parsedCommits);
  if (bump === "none") {
    const requiredAssets = input("required-assets")
      .split(",")
      .map((name) => name.trim())
      .filter(Boolean);
    if (
      latestTag &&
      latestTag.sha === targetSha &&
      booleanInput("create-release", true) &&
      requiredAssets.length
    ) {
      const release = await requestApi(
        `/repos/${repository}/releases/tags/${encodeURIComponent(latestTag.tag)}`,
        { allowNotFound: true },
      );
      if (release && requiredAssets.length) {
        const uploadedNames = new Set((await listReleaseAssets(release)).map((asset) => asset.name));
        const missing = requiredAssets.filter((name) => !uploadedNames.has(name));
        if (missing.length) {
          writeOutput("next-version", latestTag.version);
          writeOutput("changelog", release.body || "");
          writeOutput("release-needed", "true");
          console.log(`Resuming ${latestTag.tag}; missing release asset(s): ${missing.join(", ")}.`);
          return;
        }
      }
    }
    writeOutput("next-version", "");
    writeOutput("changelog", "");
    writeOutput("release-needed", "false");
    console.log("No release-triggering commits were found.");
    return;
  }

  const prefix = input("tag-prefix", "v");
  const version = incrementVersion(baseline, bump);
  const tagName = `${prefix}${version}`;
  const existingRelease = await requestApi(
    `/repos/${repository}/releases/tags/${encodeURIComponent(tagName)}`,
    { allowNotFound: true },
  );
  const existingTag = await requestApi(
    `/repos/${repository}/git/ref/tags/${encodeURIComponent(tagName)}`,
    { allowNotFound: true },
  );
  if (existingRelease || existingTag) {
    throw new Error(`Refusing to overwrite existing release tag or release "${tagName}".`);
  }

  const pullRequests = new Map();
  for (const commit of parsedCommits) {
    const pullRequest = await getPullRequestForCommit(commit.sha);
    if (pullRequest) pullRequests.set(commit.sha, pullRequest);
    commit.repository = repository;
  }
  const changelog = booleanInput("generate-changelog", true)
    ? buildChangelog(
        version,
        new Date().toISOString().slice(0, 10),
        parsedCommits,
        pullRequests,
        prefix,
      )
    : "";

  writeOutput("next-version", version);
  writeOutput("changelog", changelog);
  writeOutput("release-needed", "true");
  console.log(`Prepared ${tagName} with ${bump} version bump from ${parsedCommits.length} commit(s).`);
}

async function createTag(targetSha, tagName) {
  await requestApi(`/repos/${repository}/git/refs`, {
    method: "POST",
    body: JSON.stringify({ ref: `refs/tags/${tagName}`, sha: targetSha }),
    headers: { "Content-Type": "application/json" },
  });
}

async function resolveRefCommit(ref) {
  let object = ref.object;
  for (let depth = 0; depth < 5; depth += 1) {
    if (object.type !== "tag") return object.sha;
    const tag = await requestApi(`/repos/${repository}/git/tags/${object.sha}`);
    object = tag.object;
  }
  throw new Error("Tag object nesting is unexpectedly deep.");
}

async function publishRelease() {
  requireApiConfig();
  const targetSha = input("target-sha");
  const version = input("next-version");
  if (!/^[0-9a-f]{40}$/i.test(targetSha)) throw new Error('Input "target-sha" must be a full commit SHA.');
  parseVersion(version);
  const tagName = `${input("tag-prefix", "v")}${version}`;
  const existingRelease = await requestApi(
    `/repos/${repository}/releases/tags/${encodeURIComponent(tagName)}`,
    { allowNotFound: true },
  );
  const existingTag = await requestApi(
    `/repos/${repository}/git/ref/tags/${encodeURIComponent(tagName)}`,
    { allowNotFound: true },
  );
  const createRelease = booleanInput("create-release", true);
  if (existingRelease && createRelease) {
    if (!existingTag) {
      throw new Error(`Release "${tagName}" exists but its Git tag is missing.`);
    }
    if ((await resolveRefCommit(existingTag)) !== targetSha) {
      throw new Error(`Release "${tagName}" points to a different commit than the requested target.`);
    }
  } else if (existingRelease) {
    console.log(`Release ${tagName} already exists; skipping duplicate publication.`);
    writeOutput("release-created", "false");
    return;
  } else if (existingTag) {
    throw new Error(`Tag "${tagName}" already exists without a matching GitHub Release.`);
  }

  if (!createRelease) {
    await createTag(targetSha, tagName);
    console.log(`Created tag ${tagName}; GitHub Release creation is disabled.`);
    writeOutput("release-created", "false");
    return;
  }

  const assetsDirectory = path.resolve(input("assets-directory", "release-assets"));
  if (!fs.existsSync(assetsDirectory) || !fs.statSync(assetsDirectory).isDirectory()) {
    throw new Error(`Assets directory does not exist: ${assetsDirectory}`);
  }
  const assets = fs
    .readdirSync(assetsDirectory, { withFileTypes: true })
    .filter((entry) => entry.isFile())
    .map((entry) => ({ name: entry.name, file: path.join(assetsDirectory, entry.name) }));
  const requiredAssets = input("required-assets")
    .split(",")
    .map((name) => name.trim())
    .filter(Boolean);
  const localAssetNames = new Set(assets.map((asset) => asset.name));
  const missingAssets = requiredAssets.filter((name) => !localAssetNames.has(name));
  if (missingAssets.length) {
    throw new Error(`Required release asset(s) are missing: ${missingAssets.join(", ")}.`);
  }
  let release = existingRelease;
  if (!release) {
    const changelog = booleanInput("generate-changelog", true) ? input("changelog") : "";
    release = await requestApi(`/repos/${repository}/releases`, {
      method: "POST",
      body: JSON.stringify({
        tag_name: tagName,
        target_commitish: targetSha,
        name: tagName,
        body: changelog,
        draft: false,
        prerelease: false,
      }),
      headers: { "Content-Type": "application/json" },
    });
  }

  const existingAssetNames = new Set((await listReleaseAssets(release)).map((asset) => asset.name));
  for (const asset of assets) {
    if (existingAssetNames.has(asset.name)) {
      console.log(`Release asset ${asset.name} already exists; leaving it unchanged.`);
      continue;
    }
    const uploadUrl = new URL(release.upload_url.replace(/\{\?.*$/, ""));
    uploadUrl.searchParams.set("name", asset.name);
    const response = await fetch(uploadUrl, {
      method: "POST",
      headers: {
        Accept: "application/vnd.github+json",
        Authorization: `Bearer ${token}`,
        "Content-Type": "application/octet-stream",
        "X-GitHub-Api-Version": "2022-11-28",
      },
      body: fs.readFileSync(asset.file),
    });
    if (!response.ok) {
      throw new Error(
        `Uploading release asset "${asset.name}" failed (${response.status}): ${await response.text()}`,
      );
    }
    console.log(`Uploaded ${asset.name}.`);
  }
  writeOutput("release-created", "true");
  console.log(`Published ${tagName}: ${release.html_url}`);
}

async function main() {
  const mode = input("mode");
  if (mode === "validate-pr") return validatePullRequest();
  if (mode === "prepare-release") return prepareRelease();
  if (mode === "publish-release") return publishRelease();
  throw new Error(`Unsupported mode "${mode}".`);
}

main().catch((error) => {
  console.error(error && error.stack ? error.stack : error);
  process.exitCode = 1;
});
