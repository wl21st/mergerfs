# Specification: `iopfrd` Creation Policy for mergerfs v2.42.0

## 1. Overview & Motivation

Under stock `pfrd`, every `create` selects an eligible branch randomly with probability proportional to available free space (`spaceavail / Σ spaceavail`). On a mixed-size HDD pool (e.g., 10 drives: one 11T, three 7.3T, six 3.6T–3.7T), concurrent `rclone move --transfers > 3` transfers frequently collide onto the same HDD due to the birthday paradox:

| Concurrent transfers | Collision probability (`pfrd`) |
|---:|---:|
| 2 | 12.1% |
| 3 | 32.8% |
| 4 | 55.9% |
| 5 | 75.7% |
| 6 | 89.1% |
| 8 | 99.0% |

Lowering `cache.statfs` does not prevent these collisions because newly created files start at 0 bytes on `open(O_CREAT)` and `pfrd` has no awareness of active open files.

A time-windowed LRU (`T`) avoids collisions during initial bursts, but forces a manual trade-off:
- Too short `T` (e.g., `5s`) expires while multi-GB files are still writing.
- Too long `T` (e.g., `100s+`) keeps finished drives artificially warm and suppresses `pfrd` free-space weighting during small-file bursts.

### Why `state.open_files` Eliminates `T`
`mergerfs v2.42.0` already maintains a race-free, canonical `state.open_files` map (`boost::concurrent_flat_map<u64, OpenFile>`) containing every currently open file and its `FileInfo::branch`, and cleans it up automatically on the final `release()` even when `passthrough.io=rw` is enabled (`src/fuse_release.cpp`, `src/state.hpp`, `src/fileinfo.hpp`).

---

## 2. Design

### Goals
- Add a new creation policy named **`iopfrd`** (leaving stock `pfrd` untouched).
- Distribute new file creations onto branches with the **fewest currently open files** first (IO first).
- Break ties using exact **`pfrd` weighted random selection** proportional to `spaceavail` (space second).
- Require **no timer parameter (`T`)**, **no config changes**, **no new `open`/`release` hooks**, and **no extra persistent state**.
- Fully compatible with `passthrough.io=rw` and existing `minfreespace` / `moveonenospc` behavior.

### Non-Goals
- Automatic rebalancing of existing files.
- Changing search/action policies (delegated to `eppfrd`, matching `policy_pfrd`).

### Files Modified / Added
- `src/policy_iopfrd_core.hpp` — pure C++17 selection helper (unit-testable without FUSE).
- `src/policy_iopfrd.hpp` — `Policy::IOPFRD::{Action, Create, Search}` declarations.
- `src/policy_iopfrd.cpp` — counts open files per branch from `state.open_files.cvisit_all(...)` and calls `IOPFRDCore::select(...)`.
- `src/policies.hpp`, `src/policies.cpp` — register `iopfrd`.
- `tests/test_iopfrd.cpp` — standalone unit tests.
- `tests/test_iopfrd_integration.sh` — end-to-end FUSE mount integration tests.

### Selection Algorithm
1. Visit `state.open_files` via `cvisit_all` to build a map `branch_path -> open_count` of currently open files (readers and writers).
2. Enumerate branches using the same eligibility rules as `policy_pfrd`:
   - Skip `RO`/`NC` branches (track `EROFS`).
   - Call `fs::info(branch.path, &info)` (skip with `ENOENT` on failure, `EROFS` if read-only).
   - Skip branches with `info.spaceavail < branch.minfreespace()` (`ENOSPC`).
3. If no eligible branches remain, return `-err`.
4. Find `min_count = min(open_count)` across all eligible branches.
5. Select from eligible branches tied at `min_count`:
   - Compute `total_avail = Σ b.spaceavail` over branches tied at `min_count`.
   - If `total_avail > 0`:
     - Draw a uniform random integer `threshold = RND::rand64(total_avail)` in `[0, total_avail)`.
     - Walk tied branches accumulating `acc += b.spaceavail`; pick the first branch where `threshold < acc`.
     - Exact selection probability: **`b.spaceavail / total_avail`**.
   - Else (`total_avail == 0`):
     - Pick uniformly at random among the branches tied at `min_count`.
6. Return the chosen branch.

### Key Properties & Edge Cases
- **All branches idle (`min_count == 0`):** behaves identically to stock `pfrd`.
- **Up to `N` concurrent transfers on `N` disks:** every transfer lands on a distinct HDD (**0 collisions**).
- **More than `N` concurrent transfers (e.g., 12 on 10 disks):** every disk gets `1` open file before any gets `2`; ties at `min_count = 1` are broken by `pfrd`.
- **Fast vs. slow files:** a small file releases its branch immediately upon `close()`; a multi-GB file stays counted for the entire transfer.
- **Low space (`minfreespace`):** filtering happens *before* `min_count` evaluation, so creates wrap across remaining eligible branches without spurious `ENOSPC`.
- **Mid-write `ENOSPC`:** handled by existing `moveonenospc=pfrd`.
- **Zero leak risk:** no separate refcount is maintained; `state.open_files` is owned and cleaned up by mergerfs itself.

---

## 3. Test Coverage

### Unit Tests (`tests/test_iopfrd.cpp`)
1. `all_idle_matches_pfrd` — 20,000 trials across unequal sizes (11T / 7.3T / 3.6T ratios) match `avail / Σ avail` within ±1.5%.
2. `10_concurrent_opens_0_collisions` — 10 sequential opens on 10 branches produce 10 distinct branches.
3. `12_concurrent_opens_balanced` — 12 opens on 10 branches produce eight `1`s and two `2`s.
4. `released_branch_immediately_preferred` — branch dropping from `1 -> 0` is chosen even with minimal free space.
5. `pfrd_tiebreak_when_min_count_gt_0` — when `min_count = 1`, selection follows `avail` ratios (80/20 over 10,000 trials).
6. `low_space_shrunk_pool` — 3 eligible branches with 12 opens produce `4, 4, 4`.
7. `single_and_empty_eligible` — empty returns `false`; single always selects index `0`.
8. `zero_spaceavail_uniform_fallback` — handles `spaceavail == 0` cleanly.

### Integration Tests (`tests/test_iopfrd_integration.sh`)
Mounted on temporary directories under `/tmp` with `passthrough.io=rw`:
1. Binary version check.
2. Mount with `category.create=iopfrd,passthrough.io=rw`; verify `user.mergerfs.func.create == iopfrd`.
3. Hold 10 files open simultaneously → 1 file per branch (0 collisions).
4. Open 2 more while first 10 remain open → eight `1`s and two `2`s.
5. Close 1 file on a branch with count `1` → next open immediately lands on that released branch.
6. Verify readback integrity under `passthrough.io=rw`.
7. Verify runtime xattr switching `pfrd` ↔ `iopfrd`.

---

## 4. Building & Running Tests

```bash
make -j$(nproc) DEBUG=0
g++ -O2 -std=c++17 -Wall -Wextra -Isrc tests/test_iopfrd.cpp -o /tmp/test_iopfrd && /tmp/test_iopfrd
bash tests/test_iopfrd_integration.sh build/mergerfs
```

## 5. Usage

```bash
# In /etc/fstab (using custom binary) or live xattr:
category.create=iopfrd
# or live:
setfattr -n user.mergerfs.func.create -v iopfrd /mnt/storage0/.mergerfs
```
