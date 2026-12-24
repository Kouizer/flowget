# ADR-0010 — CLI process model: advisory single-instance lock and maintenance mode

- **Status:** Accepted
- **Date:** 2026-12-22
- **Deciders:** project owner, engineering

## Context

M2 has no user interface yet; `flowget-cli` is the test tool (K4). `DownloadManager` runs in a single
process and is the only database writer (ADR-0003, ADR-0008). There is no inter-process IPC.

Two CLI processes touching the same queue database can therefore conflict: `queue run` (S9f2) is
writing job state while an offline command edits rows. A lock file whose mere presence is tested is
not enough — a crash would leave a stale file and block every later run.

## Decision

1. **Advisory lock file.** `InstanceLock::acquire(utf8_db_path)` takes an exclusive, non-blocking
   lock on `<canonical queue.db path>.lock` and returns `locked`, `busy` (with `owner_pid` when
   readable) or `io`. Canonicalisation makes different spellings of the same path collide: absolute
   path, `.`/`..`, symlinks and parent components, and case-folding on Windows. The lock file is
   **never deleted**; the OS releases the lock when the holder exits, so a leftover file is harmless.
   The PID inside is diagnostic only and never drives lock logic.
   - Windows: `CreateFileW` with read/write sharing, then `LockFileEx(EXCLUSIVE | FAIL_IMMEDIATELY)`
     on a byte range far outside the PID text so others can still read the file.
   - POSIX: `open(O_RDWR | O_CREAT | O_CLOEXEC, 0600)` plus `flock(LOCK_EX | LOCK_NB)` — not `fcntl`,
     because `flock` also rejects a second handle from the same process.
2. **Every `queue` command takes the lock first**, including `list` and `show`. If it is held, the
   command prints the owner PID and exits with code **4** (`kuyruk başka bir işlem tarafından
   kullanılıyor (pid N). ...`). `queue run` (S9f2) holds the lock for its whole run.
3. **Maintenance mode.** `ManagerOptions::start_jobs = false` opens the database, runs startup
   recovery (`running` → `queued`) and loads snapshots, but never starts a job and never invokes the
   runner; queue-pause and schedule settings are persisted but have no effect. Mutating commands
   (`add`, `pause`, `resume`, `cancel`, `remove`) run inside this mode for one operation, then stop.
   `list` and `show` open the repository read-only: no manager, no recovery, no log-event writes;
   a `running` row is shown as `running*` with a hint that the lock is free and `queue run` recovers
   it.
4. **No external control while running.** While `queue run` holds the lock, another process cannot
   pause or cancel its jobs; the offline command exits with code 4. This is a known M2 limit. The M3
   UI lives in the same process as the manager, so it does not need this lock.

Kilit istişaridir (advisory): veritabanına erişen her yol bu protokole uymak zorundadır.

## Consequences

- The lock protects `queue` commands against each other; `get` does not take it, so `get` and
  `queue run` can still target the same `-o` file (D-019 remains open for `get`).
- Lock acquisition is cheap and lock-free of stale state: killing a holder frees the lock at once.
- Canonical path equality is exact on POSIX and case-insensitive on Windows; a bind mount or an
  uncanonicalisable path is outside the guarantee.
- Offline `show`/`list` never repair stale `running` rows; repair happens on the next mutating
  command or `queue run`.

## Rejected alternatives

| Option | Why rejected |
|---|---|
| Presence-only lock file | A crash leaves a stale file blocking all users; deleting it races with live holders |
| Mandatory file locks on the database | SQLite already serialises page access; still allows state races and does not reject on lock |
| Named mutex / named semaphore | Platform-specific lifetime and permission quirks; lock-file rule maps to one path per DB |
| IPC for live pause/cancel | Out of M2 scope; M3 UI shares the manager process |

## Ek — S9f2 (`queue run` yaşam döngüsü, 2026-12-24)

- **Yaşam döngüsü:** `queue run` kilidi alır, `DownloadManager{start_jobs=true}` başlatır; döngü
  (`cli/src/queue_run.*`) 100 ms'de `list_snapshots()` yoklar ve saftır (stdio yok, iptal bayrağı
  parametre, manager ömrü/`stop()` çağıranın). Başlangıçta `failed` satırları "önceki başarısız"
  kümesi olarak okunur; bunlar özet sayımında ayrı gösterilir, yeniden denenmez ve çıkış kodunu 1
  yapmaz. Normal kipte yeni hata → 1, iptal + bitmemiş iş → 130, aksi halde 0; `--keep-running`
  boş/engelli kuyrukta bekler.
- **Engelli kuyruk:** `DownloadManager::blocked_reason()` manager iş parçacığında hesaplanır
  (`queue_paused` > `outside_schedule`; bakım kipinde `none`). Normal kipte bekleyen iş varken ve
  çalışan yokken engel varsa döngü hemen `blocked` + exit 1 ile döner, mesaj nedeni ve bekleyen
  sayısını yazar; engelli olsa bile bekleyen iş yoksa exit 0.
- **Ctrl+C:** ilk sinyal `ConsoleCancelHandler::token()` bayrağını çevirir; döngü döner, çağıran
  `manager.stop()` çağırır. `stop()` çalışan işi iptal eder, iş `queued`'a geri alınır ve `.flowget`
  sidecar korunur; sonraki `queue run` Range/206 ile devam eder. İkinci sinyal varsayılan davranışa
  döner (süreç anında ölür); kilit OS tarafından bırakılır, sonraki `run` stale `running` satırını
  kurtarır. POSIX'te `SIGPIPE` yok sayılır; ilerleme borusu EPIPE verirse yalnız ilerleme kapanır.
- **`max_concurrent_override`:** `queue run --max-concurrent N` için geçici `ManagerOptions`
  alanıdır; `load_settings()` içinde kayıtlı `queue.max_concurrent` ve varsayılanın önüne geçer,
  1..64'e kıstırılır ve DB'ye yazılmaz. Kalıcı ayar API'si değişmez.
- **D-019 sınırı:** bu ek yalnız `queue` komutları arasındaki kilidi genişletmez; `get` aynı `-o`
  dosyasına eşzamanlı yazabilir (README Known limits).
