#!/usr/bin/env bash
set -euo pipefail

BIN="${1:-$(dirname "$0")/../build/mergerfs}"
TMPBASE="$(mktemp -d /tmp/mergerfs-iopfrd-test.XXXXXX)"
MNT="${TMPBASE}/mnt"
BRANCHES=""

cleanup() {
  if mountpoint -q "${MNT}" 2>/dev/null; then
    fusermount3 -u "${MNT}" 2>/dev/null || umount -l "${MNT}" 2>/dev/null || true
  fi
  rm -rf "${TMPBASE}"
}
trap cleanup EXIT

mkdir -p "${MNT}"
for i in $(seq 0 9); do
  d="${TMPBASE}/b${i}"
  mkdir -p "${d}"
  if [ -z "${BRANCHES}" ]; then
    BRANCHES="${d}"
  else
    BRANCHES="${BRANCHES}:${d}"
  fi
done

echo "[TEST 1] Version check"
"${BIN}" -V | head -n 1

echo "[TEST 2] Mount with category.create=iopfrd, passthrough.io=rw"
"${BIN}" -o "allow_other,passthrough.io=rw,category.create=iopfrd,minfreespace=0" "${BRANCHES}" "${MNT}"

POLICY="$(getfattr --only-values -n user.mergerfs.func.create "${MNT}/.mergerfs")"
echo "  func.create=${POLICY}"
test "${POLICY}" = "iopfrd"

echo "[TEST 3] 10 files held open simultaneously -> 1 per branch (0 collisions)"
python3 - <<PY
import os, glob
mnt = "${MNT}"
tmpbase = "${TMPBASE}"
os.makedirs(f"{mnt}/open10", exist_ok=True)
fds = []
for i in range(10):
    f = open(f"{mnt}/open10/f{i}.bin", "wb")
    f.write(f"data-{i}".encode())
    f.flush()
    fds.append(f)

for i in range(10):
    cnt = len(glob.glob(f"{tmpbase}/b{i}/open10/*"))
    assert cnt == 1, f"branch b{i} has {cnt} files (expected 1)"
print("  PASS: 10 open files distributed 1 per branch")

print("[TEST 4] 2 more opened while first 10 still open -> eight 1s, two 2s")
for i in range(10, 12):
    f = open(f"{mnt}/open10/f{i}.bin", "wb")
    f.write(f"data-{i}".encode())
    f.flush()
    fds.append(f)

counts = [len(glob.glob(f"{tmpbase}/b{i}/open10/*")) for i in range(10)]
assert sorted(counts) == [1]*8 + [2]*2, f"unexpected counts: {counts}"
print(f"  PASS: counts={counts}")

print("[TEST 5] Close one file on a branch with 1 -> next open lands there immediately")
one_branch = next(i for i, c in enumerate(counts) if c == 1)
target_name = os.path.basename(glob.glob(f"{tmpbase}/b{one_branch}/open10/*")[0])
target_idx = int(target_name[1:].split(".")[0])
fds[target_idx].close()
fds[target_idx] = None

extra = open(f"{mnt}/open10/after_release.bin", "wb")
extra.write(b"after-release")
extra.flush()
assert os.path.exists(f"{tmpbase}/b{one_branch}/open10/after_release.bin"), \
    f"expected after_release.bin on released branch b{one_branch}"
extra.close()
print(f"  PASS: after_release.bin immediately landed on released branch b{one_branch}")

for f in fds:
    if f is not None:
        f.close()
PY

echo "[TEST 6] Readback integrity under passthrough.io=rw"
for i in $(seq 0 11); do
  got="$(cat "${MNT}/open10/f${i}.bin")"
  test "${got}" = "data-${i}"
done
test "$(cat "${MNT}/open10/after_release.bin")" = "after-release"
echo "  PASS: all files intact"

echo "[TEST 7] Runtime xattr switch pfrd <-> iopfrd"
setfattr -n user.mergerfs.func.create -v pfrd "${MNT}/.mergerfs"
test "$(getfattr --only-values -n user.mergerfs.func.create "${MNT}/.mergerfs")" = "pfrd"
setfattr -n user.mergerfs.func.create -v iopfrd "${MNT}/.mergerfs"
test "$(getfattr --only-values -n user.mergerfs.func.create "${MNT}/.mergerfs")" = "iopfrd"
echo "  PASS: live switching works"

echo "[TEST 8] Mixed readers + writers counted across all 10 branches"
python3 - <<PY
import os, glob
mnt = "${MNT}"
tmpbase = "${TMPBASE}"
# Open 10 existing files for reading (one on each branch)
readers = [open(f"{mnt}/open10/f{i}.bin", "rb") for i in range(10)]
os.makedirs(f"{mnt}/rwmix", exist_ok=True)
writers = []
for i in range(10):
    f = open(f"{mnt}/rwmix/w{i}.bin", "wb")
    f.write(b"x")
    f.flush()
    writers.append(f)

counts = [len(glob.glob(f"{tmpbase}/b{i}/rwmix/*")) for i in range(10)]
assert counts == [1]*10, f"expected 1 writer per branch, got {counts}"
for f in writers + readers:
    f.close()
print("  PASS: 10 readers + 10 writers spread 1 writer per branch")
PY

echo "[TEST 9] Nested directory + close/reopen cycle (no leaked counts)"
python3 - <<PY
import os, glob
mnt = "${MNT}"
tmpbase = "${TMPBASE}"
os.makedirs(f"{mnt}/a/b/c", exist_ok=True)
fds = [open(f"{mnt}/a/b/c/n{i}.bin", "wb") for i in range(10)]
counts1 = [len(glob.glob(f"{tmpbase}/b{i}/a/b/c/*")) for i in range(10)]
assert counts1 == [1]*10, f"round 1 expected [1]*10, got {counts1}"
for f in fds:
    f.close()

os.makedirs(f"{mnt}/a/b/d", exist_ok=True)
fds2 = [open(f"{mnt}/a/b/d/m{i}.bin", "wb") for i in range(10)]
counts2 = [len(glob.glob(f"{tmpbase}/b{i}/a/b/d/*")) for i in range(10)]
assert counts2 == [1]*10, f"round 2 expected [1]*10, got {counts2}"
for f in fds2:
    f.close()
print("  PASS: nested dirs and close/reopen cycle both balanced 1 per branch")
PY

echo "[TEST 10] Read-only branch excluded (2 RW + 1 RO -> 3 files on each RW, 0 on RO)"
ROMNT="${TMPBASE}/romnt"
mkdir -p "${ROMNT}" "${TMPBASE}/rw0" "${TMPBASE}/rw1" "${TMPBASE}/ro0"
"${BIN}" -o "allow_other,passthrough.io=rw,category.create=iopfrd,minfreespace=0" \
  "${TMPBASE}/rw0=RW:${TMPBASE}/rw1=RW:${TMPBASE}/ro0=RO" "${ROMNT}"
python3 - <<PY
import os, glob
romnt = "${ROMNT}"
tmpbase = "${TMPBASE}"
fds = [open(f"{romnt}/f{i}.bin", "wb") for i in range(6)]
c_rw0 = len(glob.glob(f"{tmpbase}/rw0/*.bin"))
c_rw1 = len(glob.glob(f"{tmpbase}/rw1/*.bin"))
c_ro0 = len(glob.glob(f"{tmpbase}/ro0/*.bin"))
for f in fds:
    f.close()
assert (c_rw0, c_rw1, c_ro0) == (3, 3, 0), f"got rw0={c_rw0}, rw1={c_rw1}, ro0={c_ro0}"
print("  PASS: rw0=3, rw1=3, ro0=0")
PY
fusermount3 -u "${ROMNT}" 2>/dev/null || umount -l "${ROMNT}"

echo "ALL 10 INTEGRATION TESTS PASSED"
