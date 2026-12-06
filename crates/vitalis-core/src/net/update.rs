//! Update check: evaluation of a GitHub `releases/latest` answer, the request URL, the
//! User-Agent and the cache policy (contracts.md, "GitHub releases (update check)"; ADR 0006).
//!
//! Pure: no I/O and no state. The shell asks `is_due` before it makes the HTTPS request, sends
//! `user_agent()` with it, and hands the status and body back to `evaluate`.

use serde::{Deserialize, Serialize};
use std::cmp::Ordering;

use crate::version::VERSION;

/// `owner/repo` of the GitHub repository whose releases are checked. A build constant: while it
/// is empty, the update check is "not configured" and no request is made.
pub const UPDATE_REPOSITORY: &str = "";

/// Largest response body the core accepts.
pub const MAX_BODY_BYTES: usize = 1024 * 1024;
/// Largest running version the core accepts.
pub const MAX_VERSION_BYTES: usize = 64;

/// A successful check is reused for six hours.
pub const SUCCESS_CACHE_MS: i64 = 6 * 60 * 60 * 1000;
/// A failed check is retried after 30 seconds.
pub const FAILURE_CACHE_MS: i64 = 30 * 1000;

/// Reasons the check cannot be evaluated at all. Every other answer, including an HTTP failure
/// or an unusable body, is an `Outcome` with a status such as `error` or `rate_limited`.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum UpdateError {
    InvalidRunningVersion,
    BodyTooLarge,
    RunningVersionTooLarge,
}

/// Result of a check: the `status` field of the outcome JSON.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize)]
#[serde(rename_all = "snake_case")]
pub enum Status {
    /// The latest release is newer than the running version.
    UpdateAvailable,
    /// The latest release is the running version or older.
    UpToDate,
    /// The repository is empty or malformed; no request was made.
    NotConfigured,
    /// HTTP 403 or 429: GitHub's rate limit.
    RateLimited,
    /// HTTP 404, or a release that is a draft or a pre-release: there is nothing to offer.
    NotFound,
    /// Any other HTTP status, or a body that is not a usable release.
    Error,
}

/// The `update_cache` object of `state.json` (contracts.md).
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
pub struct UpdateCache {
    pub checked_at_ms: i64,
    pub latest: Option<String>,
    pub ok: bool,
}

/// What the shell shows, and what it stores as `update_cache`.
#[derive(Debug, Clone, PartialEq, Eq, Serialize)]
pub struct Outcome {
    pub status: Status,
    /// Latest published version without the `v` prefix; set for `update_available` and
    /// `up_to_date`.
    pub latest: Option<String>,
    /// Release page built by the core from the validated tag; set for `update_available` only.
    pub release_url: Option<String>,
    /// Entry to store as `update_cache`; `None` when no request was evaluated.
    pub cache: Option<UpdateCache>,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
struct Version {
    major: u64,
    minor: u64,
    patch: u64,
    revision: u64,
    prerelease: bool,
}

impl Version {
    /// Strict version: MAJOR.MINOR.PATCH with an optional fourth numeric revision,
    /// optional -prerelease, and optional +build (ignored). Missing revision means zero.
    /// A leading `v` is not accepted here; tags strip it before calling this.
    fn parse(text: &str) -> Option<Self> {
        let (rest, build) = match text.split_once('+') {
            Some((rest, build)) => (rest, Some(build)),
            None => (text, None),
        };
        if let Some(build) = build {
            if !valid_identifiers(build) {
                return None;
            }
        }
        let (core, prerelease) = match rest.split_once('-') {
            Some((core, prerelease)) => (core, Some(prerelease)),
            None => (rest, None),
        };
        if let Some(prerelease) = prerelease {
            if !valid_identifiers(prerelease) {
                return None;
            }
        }
        let parts = core.split('.').collect::<Vec<_>>();
        if !(3..=4).contains(&parts.len()) {
            return None;
        }
        let major = parse_number(parts[0])?;
        let minor = parse_number(parts[1])?;
        let patch = parse_number(parts[2])?;
        let revision = parts.get(3).map_or(Some(0), |part| parse_number(part))?;
        Some(Self {
            major,
            minor,
            patch,
            revision,
            prerelease: prerelease.is_some(),
        })
    }
}

impl Ord for Version {
    fn cmp(&self, other: &Self) -> Ordering {
        (self.major, self.minor, self.patch, self.revision)
            .cmp(&(other.major, other.minor, other.patch, other.revision))
            // With equal numbers a pre-release sorts below the release.
            .then_with(|| other.prerelease.cmp(&self.prerelease))
    }
}

impl PartialOrd for Version {
    fn partial_cmp(&self, other: &Self) -> Option<Ordering> {
        Some(self.cmp(other))
    }
}

/// Dot-separated, non-empty identifiers of [0-9A-Za-z-].
fn valid_identifiers(text: &str) -> bool {
    text.split('.').all(|identifier| {
        !identifier.is_empty()
            && identifier
                .bytes()
                .all(|byte| byte.is_ascii_alphanumeric() || byte == b'-')
    })
}

/// Unsigned decimal without leading zeros (a lone "0" is allowed) that fits in u64.
fn parse_number(text: &str) -> Option<u64> {
    let digits_only = !text.is_empty() && text.bytes().all(|byte| byte.is_ascii_digit());
    if !digits_only || (text.len() > 1 && text.starts_with('0')) {
        return None;
    }
    text.parse::<u64>().ok()
}

/// Shape check applied to the trimmed tag before semver parsing: `^[vV]?[0-9A-Za-z.+-]+$`.
fn tag_chars_valid(tag: &str) -> bool {
    !tag.is_empty()
        && tag
            .bytes()
            .all(|byte| byte.is_ascii_alphanumeric() || matches!(byte, b'.' | b'+' | b'-'))
}

fn strip_v(tag: &str) -> &str {
    tag.strip_prefix(['v', 'V']).unwrap_or(tag)
}

/// `owner/repo` made of GitHub's name characters only, so that no path, query or dot-segment
/// can be injected into the request URL.
fn valid_repository(repository: &str) -> bool {
    let Some((owner, repo)) = repository.split_once('/') else {
        return false;
    };
    let owner_ok = !owner.is_empty()
        && owner
            .bytes()
            .all(|byte| byte.is_ascii_alphanumeric() || byte == b'-');
    let repo_ok = !repo.is_empty()
        && repo != "."
        && repo != ".."
        && repo
            .bytes()
            .all(|byte| byte.is_ascii_alphanumeric() || matches!(byte, b'-' | b'_' | b'.'));
    owner_ok && repo_ok
}

#[derive(Deserialize)]
struct ReleaseBody {
    tag_name: String,
    #[serde(default)]
    draft: bool,
    #[serde(default)]
    prerelease: bool,
}

/// GitHub API URL of the latest release of `repository`, or `None` when it is empty or
/// malformed. Use `UPDATE_REPOSITORY` for the build value.
pub fn request_url(repository: &str) -> Option<String> {
    valid_repository(repository)
        .then(|| format!("https://api.github.com/repos/{repository}/releases/latest"))
}

/// Value of the `User-Agent` header of every HTTPS request: `Vitalis/<version>`.
pub fn user_agent() -> String {
    format!("Vitalis/{VERSION}")
}

/// Whether a check is due now: there is no cache, the cache is older than its window (six
/// hours after a success, 30 seconds after a failure), or it is stamped in the future, which
/// means the clock moved back.
pub fn is_due(cache: Option<&UpdateCache>, now_ms: i64) -> bool {
    let Some(cache) = cache else {
        return true;
    };
    let elapsed = now_ms.saturating_sub(cache.checked_at_ms);
    if elapsed < 0 {
        return true;
    }
    let window = if cache.ok {
        SUCCESS_CACHE_MS
    } else {
        FAILURE_CACHE_MS
    };
    elapsed >= window
}

/// Evaluates the answer of the releases endpoint for `repository`.
///
/// `http_status` and `body` are what the shell received, and `now_ms` is the wall-clock time of
/// the answer. The sizes are checked first. An empty or malformed `repository` gives
/// `not_configured` without looking at the status or the body.
pub fn evaluate(
    repository: &str,
    running_version: &str,
    http_status: u32,
    body: &[u8],
    now_ms: i64,
) -> Result<Outcome, UpdateError> {
    if running_version.len() > MAX_VERSION_BYTES {
        return Err(UpdateError::RunningVersionTooLarge);
    }
    let running = Version::parse(running_version).ok_or(UpdateError::InvalidRunningVersion)?;
    if body.len() > MAX_BODY_BYTES {
        return Err(UpdateError::BodyTooLarge);
    }
    if !valid_repository(repository) {
        return Ok(Outcome {
            status: Status::NotConfigured,
            latest: None,
            release_url: None,
            cache: None,
        });
    }
    Ok(match http_status {
        200 => evaluate_release(repository, &running, body, now_ms),
        404 => failed(Status::NotFound, now_ms),
        403 | 429 => failed(Status::RateLimited, now_ms),
        _ => failed(Status::Error, now_ms),
    })
}

/// Outcome of a failed check: nothing is known as latest, and the cache uses the short window.
fn failed(status: Status, now_ms: i64) -> Outcome {
    Outcome {
        status,
        latest: None,
        release_url: None,
        cache: Some(UpdateCache {
            checked_at_ms: now_ms,
            latest: None,
            ok: false,
        }),
    }
}

fn evaluate_release(repository: &str, running: &Version, body: &[u8], now_ms: i64) -> Outcome {
    let release: ReleaseBody = match serde_json::from_slice(body) {
        Ok(release) => release,
        Err(_) => return failed(Status::Error, now_ms),
    };
    if release.draft || release.prerelease {
        return failed(Status::NotFound, now_ms);
    }
    let tag = release.tag_name.trim();
    if !tag_chars_valid(tag) {
        return failed(Status::Error, now_ms);
    }
    let bare_tag = strip_v(tag);
    let remote = match Version::parse(bare_tag) {
        Some(remote) => remote,
        None => return failed(Status::Error, now_ms),
    };
    if remote.prerelease {
        return failed(Status::NotFound, now_ms);
    }
    let latest = bare_tag
        .split_once('+')
        .map_or(bare_tag, |(version, _)| version)
        .to_string();
    let (status, release_url) = if remote > *running {
        let url = format!("https://github.com/{repository}/releases/tag/{tag}");
        (Status::UpdateAvailable, Some(url))
    } else {
        (Status::UpToDate, None)
    };
    Outcome {
        status,
        latest: Some(latest.clone()),
        release_url,
        cache: Some(UpdateCache {
            checked_at_ms: now_ms,
            latest: Some(latest),
            ok: true,
        }),
    }
}

/// Serializes an outcome as the JSON text the shells read.
pub fn outcome_to_json(outcome: &Outcome) -> String {
    serde_json::to_string(outcome).expect("update outcome serializes")
}

#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::{json, Value};

    const REPO: &str = "owner/vitalis";
    const NOW: i64 = 1_796_475_900_000;

    fn run(running: &str, status: u32, body: &str) -> Outcome {
        evaluate(REPO, running, status, body.as_bytes(), NOW)
            .expect("evaluate should accept these inputs")
    }

    fn status_of(running: &str, status: u32, body: &str) -> Status {
        run(running, status, body).status
    }

    fn tag_body(tag: &str) -> String {
        json!({ "tag_name": tag }).to_string()
    }

    #[test]
    fn equal_version_is_up_to_date() {
        let outcome = run("1.2.3", 200, &tag_body("v1.2.3"));
        assert_eq!(outcome.status, Status::UpToDate);
        assert_eq!(outcome.latest.as_deref(), Some("1.2.3"));
        assert_eq!(outcome.release_url, None);
    }

    #[test]
    fn lower_remote_is_up_to_date() {
        assert_eq!(
            status_of("1.2.3", 200, &tag_body("v1.2.2")),
            Status::UpToDate
        );
        assert_eq!(
            status_of("1.2.3", 200, &tag_body("v1.1.9")),
            Status::UpToDate
        );
        assert_eq!(
            status_of("1.2.3", 200, &tag_body("v0.9.9")),
            Status::UpToDate
        );
    }

    #[test]
    fn higher_patch_minor_or_major_is_update_available() {
        assert_eq!(
            status_of("1.2.3", 200, &tag_body("v1.2.4")),
            Status::UpdateAvailable
        );
        assert_eq!(
            status_of("1.2.3", 200, &tag_body("v1.3.0")),
            Status::UpdateAvailable
        );
        assert_eq!(
            status_of("1.2.3", 200, &tag_body("v2.0.0")),
            Status::UpdateAvailable
        );
    }

    #[test]
    fn update_available_carries_latest_and_release_url() {
        let outcome = run("0.1.0", 200, &tag_body("v0.2.0"));
        assert_eq!(outcome.status, Status::UpdateAvailable);
        assert_eq!(outcome.latest.as_deref(), Some("0.2.0"));
        assert_eq!(
            outcome.release_url.as_deref(),
            Some("https://github.com/owner/vitalis/releases/tag/v0.2.0")
        );
    }

    #[test]
    fn minor_compares_numerically() {
        assert_eq!(
            status_of("0.9.0", 200, &tag_body("v0.10.0")),
            Status::UpdateAvailable
        );
        assert_eq!(
            status_of("0.10.0", 200, &tag_body("v0.9.0")),
            Status::UpToDate
        );
    }

    #[test]
    fn leading_v_and_capital_v_are_accepted_in_tags() {
        let lower = run("0.1.0", 200, &tag_body("v0.2.0"));
        assert_eq!(lower.status, Status::UpdateAvailable);
        assert_eq!(lower.latest.as_deref(), Some("0.2.0"));
        let upper = run("0.1.0", 200, &tag_body("V0.2.0"));
        assert_eq!(upper.status, Status::UpdateAvailable);
        assert_eq!(upper.latest.as_deref(), Some("0.2.0"));
    }

    #[test]
    fn installed_prerelease_is_older_than_release() {
        assert_eq!(
            status_of("1.0.0-rc.1", 200, &tag_body("v1.0.0")),
            Status::UpdateAvailable
        );
    }

    #[test]
    fn remote_prerelease_is_never_offered() {
        assert_eq!(
            status_of("1.0.0", 200, &tag_body("v1.0.0-rc.1")),
            Status::NotFound
        );
    }

    #[test]
    fn prerelease_orders_below_release_only_with_equal_numbers() {
        let rc = Version::parse("1.0.0-rc.1").expect("valid");
        let release = Version::parse("1.0.0").expect("valid");
        let next = Version::parse("1.0.1-rc.1").expect("valid");
        assert!(rc < release);
        assert!(rc < next);
        assert!(release < next);
    }

    #[test]
    fn draft_or_prerelease_flag_is_not_found() {
        let draft = json!({ "tag_name": "v9.0.0", "draft": true }).to_string();
        assert_eq!(status_of("1.0.0", 200, &draft), Status::NotFound);
        let prerelease = json!({ "tag_name": "v9.0.0", "prerelease": true }).to_string();
        assert_eq!(status_of("1.0.0", 200, &prerelease), Status::NotFound);
        let both = json!({ "tag_name": "v9.0.0", "draft": true, "prerelease": true }).to_string();
        assert_eq!(status_of("1.0.0", 200, &both), Status::NotFound);
    }

    #[test]
    fn four_component_release_tags_compare_with_three_component_versions() {
        assert_eq!(
            status_of("0.1.4", 200, &tag_body("v0.1.3.1")),
            Status::UpToDate
        );
        let update = run("0.1.3", 200, &tag_body("v0.1.3.1"));
        assert_eq!(update.status, Status::UpdateAvailable);
        assert_eq!(update.latest.as_deref(), Some("0.1.3.1"));
        assert_eq!(
            status_of("0.1.3", 200, &tag_body("v0.1.3.0")),
            Status::UpToDate
        );
        assert_eq!(
            status_of("0.1.3.1", 200, &tag_body("v0.1.3")),
            Status::UpToDate
        );
    }

    #[test]
    fn malformed_tags_are_error() {
        for tag in [
            "1.2",
            "1.2.3.4.5",
            "01.2.3",
            "v",
            "",
            "1.2.x",
            "../x",
            "1.2.3.04",
        ] {
            assert_eq!(
                status_of("1.0.0", 200, &tag_body(tag)),
                Status::Error,
                "tag {tag:?} should be rejected"
            );
        }
    }

    #[test]
    fn unusable_200_bodies_are_error() {
        assert_eq!(status_of("1.0.0", 200, "{}"), Status::Error);
        assert_eq!(
            status_of("1.0.0", 200, r#"{"tag_name": 100}"#),
            Status::Error
        );
        assert_eq!(status_of("1.0.0", 200, "{not json"), Status::Error);
        assert_eq!(status_of("1.0.0", 200, ""), Status::Error);
    }

    #[test]
    fn http_statuses_map_to_outcomes() {
        assert_eq!(status_of("1.0.0", 404, ""), Status::NotFound);
        assert_eq!(status_of("1.0.0", 403, ""), Status::RateLimited);
        assert_eq!(status_of("1.0.0", 429, ""), Status::RateLimited);
        assert_eq!(status_of("1.0.0", 500, ""), Status::Error);
        assert_eq!(status_of("1.0.0", 304, ""), Status::Error);
    }

    #[test]
    fn release_url_is_built_from_tag_and_ignores_html_url() {
        let body = json!({
            "tag_name": "v0.2.0",
            "html_url": "https://evil.example/phish",
        })
        .to_string();
        let outcome = run("0.1.0", 200, &body);
        assert_eq!(outcome.status, Status::UpdateAvailable);
        assert_eq!(
            outcome.release_url.as_deref(),
            Some("https://github.com/owner/vitalis/releases/tag/v0.2.0")
        );
    }

    #[test]
    fn build_metadata_in_tag_is_ignored_for_version_but_not_url() {
        let outcome = run("1.0.0", 200, &tag_body("v1.0.0+build.5"));
        assert_eq!(outcome.status, Status::UpToDate);
        assert_eq!(outcome.latest.as_deref(), Some("1.0.0"));
        let newer = run("0.9.0", 200, &tag_body("v1.0.0+build.5"));
        assert_eq!(newer.latest.as_deref(), Some("1.0.0"));
        assert_eq!(
            newer.release_url.as_deref(),
            Some("https://github.com/owner/vitalis/releases/tag/v1.0.0+build.5")
        );
    }

    #[test]
    fn malformed_running_version_is_rejected() {
        for running in ["abc", "", "1.2", "v1.0.0", "1.0.0 ", "01.0.0"] {
            assert_eq!(
                evaluate(REPO, running, 200, b"{}", NOW),
                Err(UpdateError::InvalidRunningVersion),
                "running version {running:?} should be rejected"
            );
        }
    }

    #[test]
    fn oversized_running_version_is_rejected() {
        let running = format!("1.0.0-{}", "a".repeat(MAX_VERSION_BYTES));
        assert_eq!(
            evaluate(REPO, &running, 200, b"{}", NOW),
            Err(UpdateError::RunningVersionTooLarge)
        );
    }

    #[test]
    fn oversized_body_is_rejected() {
        let body = vec![b' '; MAX_BODY_BYTES + 1];
        assert_eq!(
            evaluate(REPO, "1.0.0", 200, &body, NOW),
            Err(UpdateError::BodyTooLarge)
        );
    }

    #[test]
    fn running_version_is_strict_semver() {
        assert!(Version::parse(VERSION).is_some());
    }

    #[test]
    fn empty_repository_is_not_configured_without_a_request() {
        for status in [200, 404, 500] {
            let body = tag_body("v9.0.0");
            let outcome = evaluate("", "1.0.0", status, body.as_bytes(), NOW)
                .expect("evaluate should accept these inputs");
            assert_eq!(outcome.status, Status::NotConfigured);
            assert_eq!(outcome.latest, None);
            assert_eq!(outcome.release_url, None);
            assert_eq!(outcome.cache, None);
        }
    }

    #[test]
    fn malformed_repository_is_not_configured() {
        for repository in ["owner", "owner/", "/vitalis", "a/b/c", "owner/../x"] {
            assert_eq!(
                evaluate(repository, "1.0.0", 200, tag_body("v9.0.0").as_bytes(), NOW)
                    .expect("evaluate should accept these inputs")
                    .status,
                Status::NotConfigured,
                "repository {repository:?} should not be configured"
            );
        }
    }

    #[test]
    fn request_url_is_built_from_repository() {
        assert_eq!(
            request_url("owner/vitalis").as_deref(),
            Some("https://api.github.com/repos/owner/vitalis/releases/latest")
        );
        assert_eq!(
            request_url("my-org/my.repo_1").as_deref(),
            Some("https://api.github.com/repos/my-org/my.repo_1/releases/latest")
        );
    }

    #[test]
    fn request_url_rejects_empty_and_injected_repositories() {
        for repository in [
            "",
            "owner",
            "owner/",
            "/vitalis",
            "a/b/c",
            "owner/.",
            "owner/..",
            "owner/vitalis?x=1",
            "owner/vi talis",
            "owner/vitalis#frag",
        ] {
            assert_eq!(request_url(repository), None, "repository {repository:?}");
        }
    }

    #[test]
    fn user_agent_names_the_running_version() {
        assert_eq!(user_agent(), format!("Vitalis/{VERSION}"));
    }

    #[test]
    fn successful_check_is_cached_for_six_hours() {
        let outcome = run("0.1.0", 200, &tag_body("v0.2.0"));
        let cache = outcome.cache.expect("a completed check is cached");
        assert_eq!(
            cache,
            UpdateCache {
                checked_at_ms: NOW,
                latest: Some("0.2.0".to_string()),
                ok: true,
            }
        );
        assert!(!is_due(Some(&cache), NOW + 6 * 60 * 60 * 1000 - 1));
        assert!(is_due(Some(&cache), NOW + 6 * 60 * 60 * 1000));

        let current = run("0.2.0", 200, &tag_body("v0.2.0"));
        assert_eq!(current.cache.map(|cache| cache.ok), Some(true));
    }

    #[test]
    fn failed_check_is_cached_for_thirty_seconds() {
        for (status, expected) in [
            (404, Status::NotFound),
            (403, Status::RateLimited),
            (429, Status::RateLimited),
            (500, Status::Error),
        ] {
            let outcome = run("0.1.0", status, "");
            assert_eq!(outcome.status, expected);
            let cache = outcome.cache.expect("a failed check is cached");
            assert_eq!(
                cache,
                UpdateCache {
                    checked_at_ms: NOW,
                    latest: None,
                    ok: false,
                }
            );
            assert!(!is_due(Some(&cache), NOW + 29_999));
            assert!(is_due(Some(&cache), NOW + 30_000));
        }
    }

    #[test]
    fn invalid_body_is_cached_as_failure() {
        let cache = run("0.1.0", 200, "{}")
            .cache
            .expect("a failed check is cached");
        assert!(!cache.ok);
        assert!(is_due(Some(&cache), NOW + 30_000));
    }

    #[test]
    fn missing_cache_is_due_and_a_cache_from_the_future_is_due() {
        assert!(is_due(None, NOW));
        let cache = UpdateCache {
            checked_at_ms: NOW + 60_000,
            latest: None,
            ok: true,
        };
        assert!(is_due(Some(&cache), NOW));
    }

    #[test]
    fn update_cache_matches_state_json_shape() {
        let cache = UpdateCache {
            checked_at_ms: 1_796_475_900_000,
            latest: Some("0.1.0".to_string()),
            ok: true,
        };
        assert_eq!(
            serde_json::to_value(&cache).expect("cache serializes"),
            json!({"checked_at_ms": 1_796_475_900_000_i64, "latest": "0.1.0", "ok": true})
        );
        let parsed: UpdateCache = serde_json::from_value(json!({
            "checked_at_ms": 1_796_475_900_000_i64,
            "latest": null,
            "ok": false,
        }))
        .expect("cache deserializes");
        assert_eq!(parsed.latest, None);
        assert!(!parsed.ok);
    }

    #[test]
    fn outcome_json_uses_contract_names() {
        let text = outcome_to_json(&run("0.1.0", 200, &tag_body("v0.2.0")));
        let value: Value = serde_json::from_str(&text).expect("outcome must be JSON");
        assert_eq!(value["status"], "update_available");
        assert_eq!(value["latest"], "0.2.0");
        assert_eq!(value["cache"]["checked_at_ms"], NOW);
        assert_eq!(value["cache"]["ok"], true);

        let text = outcome_to_json(&run("0.1.0", 429, ""));
        let value: Value = serde_json::from_str(&text).expect("outcome must be JSON");
        assert_eq!(value["status"], "rate_limited");
        assert!(value["latest"].is_null());

        let text = outcome_to_json(&evaluate("", "0.1.0", 200, b"", NOW).expect("accepted"));
        let value: Value = serde_json::from_str(&text).expect("outcome must be JSON");
        assert_eq!(value["status"], "not_configured");
        assert!(value["cache"].is_null());
    }
}
