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

echo "ALL 7 INTEGRATION TESTS PASSED"
