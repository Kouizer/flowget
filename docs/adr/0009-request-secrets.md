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
   there).

3. **They are masked wherever they are shown.** `secret_mask` is the single gate:
   - sensitive header names (`authorization`, `proxy-authorization`, `cookie`, `set-cookie`,
     `x-api-key`, `x-auth-token`) are never printed with their value;
   - URL userinfo is replaced with `***`;
   - query-string values of known secret parameters (`token`, `access_token`, `signature`, `sig`,
     `key`, `api_key`) are replaced before a URL reaches a log line or an error message;
   - `describe_error` and every log/event write pass through that gate, so neither a log file nor a
     `log_events` row can contain one of them.

   The first, second and fourth bullets exist since S8d. The query-string bullet is part of this
   decision and is implemented in S9e, together with the settings/log tables that first surface
   such URLs; S9a's database layer already routes every SQLite message through the same gate.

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
- `secret_mask` grows one rule (query-string values); the existing unit tests pin the old behaviour
  so the change is visible.

## Rejected alternatives

| Option | Why rejected |
|---|---|
| Encrypt everything with DPAPI in M2 | Key management, plaintext-to-encrypted migration and a Windows/Android split before any UI exists |
| Store only a masked URL and ask the user again on resume | A queue that cannot resume without the user is not a queue |
| Put the DB in the install directory | Not writable for a per-user install, and one profile would share another profile's queue |
| Keep jobs only in the sidecar | No queue queries, no atomic multi-field updates, no priority ordering (ADR-0003) |
