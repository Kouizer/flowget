# ADR-0009 — Storage of request secrets

- **Status:** Accepted
- **Date:** 2026-12-14
- **Deciders:** project owner, engineering

## Context

A queued download is only resumable if the engine keeps everything needed to repeat the request:
the URL (including its query string), `Cookie`/`Set-Cookie` state, `Referer`, `User-Agent`, custom
headers, and proxy settings including a proxy password. Some of those values are credentials: a
signed download URL usually carries `token` or `signature` in the query string, and a proxy password
is a real secret.

The M2 queue stores jobs in SQLite so they survive restarts. Two questions follow: where does that
file live, and what do we do about secrets in it?

S8d already stopped writing the URL *userinfo* password into the resume sidecar and masks it in
error messages (`mask_url_userinfo`, `describe_error`). That protects one class of secret in one
place; the database adds a second storage location with a much longer lifetime.

## Decision

1. **The database lives in the per-user profile directory** (`%LOCALAPPDATA%\FlowGet\flowget.db` on
   Windows; the app-private directory on Android). It is a plain SQLite file, created with the
   user's own permissions — on POSIX 0600 when the file is created, and relying on profile ACLs on
   Windows where a new file inherits the user profile's ACL. Dart never opens it (ADR-0003). S9b
   creates the queue database at that path; S9a only ships the framework and tests it in temporary
   directories.

2. **Request secrets are stored in plain text.** The URL query string, cookies, custom headers and
   the proxy password are written as-is, because the engine must be able to repeat the request after
   a restart. The sidecar keeps the same rule for the URL query string (S8d masks only userinfo
   there; see the S9e sidecar note below).

3. **They are masked wherever they are shown.** `secret_mask` is the single gate:
   - sensitive header names (`authorization`, `proxy-authorization`, `cookie`, `set-cookie`,
     `x-api-key`, `x-auth-token`) are never printed with their value;
   - URL userinfo is replaced with `***`;
   - **every query-string value is replaced with `***`, while keys, valueless flags, path, userinfo
     and fragment stay readable** (S9e decision: a known-name blacklist leaks signed URL parameters
     with arbitrary names such as `X-Amz-Signature`; debug output only needs the keys);
   - `describe_error`, `mask_urls_in_text` (every embedded URL in free text) and every log/event
     write pass through that gate, so neither a log file nor a `log_events` row can contain one of
     them.

   The first, second and fourth bullets exist since S8d; the query-string rule was tightened from a
   parameter blacklist to "mask all values" in S9e together with the settings/log tables that first
   surface such URLs; S9a's database layer already routes every SQLite message through the same
   gate.

### S9e addendum (2026-12-19): query masking, validation, sidecar

- **Query masking rules.** `mask_url_query` masks every `key=value` value after the first `?`
  (before any `#`): `https://h/p?a=1&token=abc#frag` → `https://h/p?a=***&token=***#frag`. `&` and
  `;` delimit pairs; percent-encoded `%26`/`%3D`/`=` inside a value are data and stay one masked
  value; an empty/absent query or a `?` inside the fragment is returned unchanged; `?=1` → `?=***`
  and `a=` → `a=***`. `mask_urls_in_text` applies userinfo masking and query masking to each
  embedded URL token (`scheme://` onwards) in error messages, logs and events.
- **Validation at persistence (injection checks, not encryption).** Job options (schema v4) and the
  global `net.*`/`retry.*` settings are validated in the repository/settings layer before a write:
  header names are RFC tokens, non-empty and ≤ 128 bytes (stored ASCII-lowercase, duplicate names
  deduplicated case-insensitively with the last value winning); header values and `User-Agent` may
  not contain CR, LF or NUL; at most 64 headers and ≤ 16 KiB per value; engine-managed headers are
  rejected (`Host`, `Content-Length`, `Transfer-Encoding`, `Range`, `If-Range`, `Accept-Encoding`,
  `User-Agent` — derived from `curl_common.cpp` and the engines); `expected_sha256` is empty or 64
  lowercase hex digits; connections 0..64 per job and 1..64 globally; proxy URLs go through
  `flowget::is_valid_proxy_url` (empty = explicitly disabled, `nullopt` = no per-job choice).
  `Proxy-Authorization` stays allowed because the transport routes it through `CURLOPT_PROXYHEADER`
  only (S8d D2). Validation rejects a bad write with `invalid_argument` and leaves no row behind;
  corrupt stored values read back as `corrupt`, never a silent default. Row contents themselves
  remain plaintext per decision 2.
- **Sidecar stays on option (a): the stored URL is not query-masked.** `resume_url_matches`
  compares `mask_url_userinfo` only. A query-masked comparison is rejected because it would equate
  `?id=1` and `?id=2` and could resume the wrong bytes into the wrong file. Option (a), chosen and
  applied: the sidecar keeps the full URL (including any query token) in plain text, next to the
  output file with the same directory permissions as the output (no separate ACL; the DB's POSIX
  0600 rule does not extend to the sidecar). Option (b), not implemented and left to the owner's
  decision: write the SHA-256 digest of the full URL into the sidecar instead of the URL, bump the
  sidecar version and keep reading old sidecars; that hides the token in the sidecar at rest but
  adds versioning/migration work. Both options and their cost/risk are recorded in
  `tasks/archive/S9e.md`.
- **Header masking at the error-message boundaries.** `describe_error` masks URL userinfo/query
  values and sensitive header values in both download summaries and probe errors. The repository
  applies `mask_sensitive_headers_in_text` on write (`validate_update`) and on read
  (`read_job_row`), so a `JobUpdate` carrying `Authorization: Bearer ...` never stores or returns
  the raw value; the manager snapshot relies on `describe_error` (no duplicate layer).
- **Display helper.** `mask_job_options_for_display` masks sensitive header values to `***` and
  masks the proxy userinfo and query values; per-job options are not placed in `DownloadJob` or
  `JobSnapshot`, so queue snapshots never carry them.
- **Proxy verification scope (fake proxies, S9e).** Proxy paths are verified against local fake
  proxies that never speak TLS: a plain HTTP proxy must receive the absolute-form request line
  (`GET http://127.0.0.1:<port>/path HTTP/1.1`) and, with credentials, `Proxy-Authorization:
  Basic ...`, and relay the body end-to-end; SOCKS5 is verified through the greeting/method
  negotiation, the user/pass sub-negotiation and the CONNECT request (`socks5h://` sends the
  domain as `atyp=0x03`, `socks5://` resolves locally). **HTTPS-CONNECT is verified only at the
  request level:** the fake proxy records the `CONNECT host:443` line, `Host` and
  `Proxy-Authorization`, answers `200 Connection established` and closes; the download ends with
  the transport's TLS/connection error class and **the TLS handshake inside the tunnel is not
  validated in CI**. `https://` proxies (TLS to the proxy) and `socks4` are acceptance-only. Leak
  tests assert that a proxy password, a job `Authorization` header and a `?token=` query value
  never appear in summaries, manager/DB error messages, log events or the sidecar. These limits
  are also stated in README "Known limits".

4. **Encryption is deliberately out of M2.** DPAPI (Windows) or Keystore (Android) would protect the
   file at rest, but it adds key management, a migration path for existing plaintext rows, and a
   platform-specific split. It is reconsidered **before the M3 UI ships** (the UI is the first place
   a user can see the stored values) and **before M4 accepts requests from a browser extension** (a
   new untrusted input path). Android would need a different mechanism, so it is not a copy of the
   Windows decision.

5. Database diagnostics stay short: a failed statement reports the SQLite code and message, never
   the SQL text or the bound values that produced it.

## Consequences

- A user who can read the profile directory can read their own tokens. This matches what every
  mainstream download manager does; it is a stated limit, not an oversight.
- Masking is testable without touching the database: the gate is a pure function, and the
  `log_events` writer is the only place that needs an end-to-end test.
- Because the raw value must survive a restart, hashing or dropping query parameters at enqueue time
  is not an option: it would break signed URLs on resume.
- `secret_mask` masks all query values (one rule, keys kept); the existing unit tests pin the old
  behaviour so the change is visible.

## Rejected alternatives

| Option | Why rejected |
|---|---|
| Encrypt everything with DPAPI in M2 | Key management, plaintext-to-encrypted migration and a Windows/Android split before any UI exists |
| Store only a masked URL and ask the user again on resume | A queue that cannot resume without the user is not a queue |
| Put the DB in the install directory | Not writable for a per-user install, and one profile would share another profile's queue |
| Keep jobs only in the sidecar | No queue queries, no atomic multi-field updates, no priority ordering (ADR-0003) |
| Compare resume URLs through `mask_url_query` as well | `?id=1` and `?id=2` would look identical and the engine could resume the wrong bytes into the wrong file; the sidecar keeps the full URL (option (a) in the S9e addendum) |
| Mask only a blacklist of query parameter names | Signed URLs use arbitrary names (`X-Amz-Signature`, ...), so the blacklist leaks; masking every value keeps the keys that debugging needs |
