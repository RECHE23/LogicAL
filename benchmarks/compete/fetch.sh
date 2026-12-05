#!/usr/bin/env bash
# Downloads pinned, SHA-256 checksummed standard benchmark instances for LogicAL's head-to-head campaign into
# benchmarks/compete/data/ (gitignored). Idempotent: already-verified archives are reused without re-downloading.
#
# Usage:
#   bash benchmarks/compete/fetch.sh [--smoke] [--data-dir PATH]
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
DATA_DIR="${SCRIPT_DIR}/data"
SMOKE=0

while [[ $# -gt 0 ]]; do
  case "$1" in
    --smoke)
      SMOKE=1
      shift
      ;;
    --data-dir)
      DATA_DIR="$2"
      shift 2
      ;;
    -h|--help)
      sed -n '2,6p' "$0"
      exit 0
      ;;
    *)
      echo "fetch.sh: unknown option '$1'" >&2
      exit 2
      ;;
  esac
done

PYTHON="${PYTHON:-python3}"

if [[ "$SMOKE" -eq 1 ]]; then
  "$PYTHON" "${SCRIPT_DIR}/prepare_data.py" --smoke --data-dir "$DATA_DIR"
  exit 0
fi

command -v curl >/dev/null 2>&1 || { echo "fetch.sh: curl is required" >&2; exit 1; }
command -v sha256sum >/dev/null 2>&1 || { echo "fetch.sh: sha256sum is required" >&2; exit 1; }

ARCHIVES="${DATA_DIR}/archives"
mkdir -p "$ARCHIVES"

fetch_pinned() {
  local name="$1"
  local url="$2"
  local expected_sha="$3"
  local dst="${ARCHIVES}/${name}"

  if [[ -f "$dst" ]]; then
    local actual
    actual="$(sha256sum "$dst" | awk '{print $1}')"
    if [[ "$actual" == "$expected_sha" ]]; then
      echo "  [cached]   ${name}"
      return 0
    fi
    echo "  [mismatch] ${name} (cached sha256=${actual}, re-downloading)"
    rm -f "$dst"
  fi

  echo "  [download] ${name}"
  local tmp="${dst}.part"
  local ok=0
  for attempt in 1 2 3 4; do
    if curl -fsSL --connect-timeout 20 --speed-time 30 --speed-limit 500 --max-time 180 "$url" -o "$tmp"; then
      ok=1
      break
    fi
    rm -f "$tmp"
    if [[ "$attempt" -lt 4 ]]; then
      echo "  [retry ${attempt}]  ${name} failed, retrying in $((attempt * 3))s..." >&2
      sleep "$((attempt * 3))"
    fi
  done
  if [[ "$ok" -ne 1 ]]; then
    echo "fetch.sh: failed to download ${name} from ${url}" >&2
    exit 1
  fi
  local actual
  actual="$(sha256sum "$tmp" | awk '{print $1}')"
  if [[ "$actual" != "$expected_sha" ]]; then
    rm -f "$tmp"
    echo "fetch.sh: SHA-256 mismatch for ${name}" >&2
    echo "  expected: ${expected_sha}" >&2
    echo "  actual:   ${actual}" >&2
    exit 1
  fi
  mv "$tmp" "$dst"
}

echo "==> Fetching pinned SATLIB & SAT-Competition Anni 2022 (benchmark-database.de) instances"
fetch_pinned "uf250-1065.tar.gz" \
  "https://www.cs.ubc.ca/~hoos/SATLIB/Benchmarks/SAT/RND3SAT/uf250-1065.tar.gz" \
  "ebe9b90d674bfd4d3cc76ed048f144e2728b1758cb8aac157c7ce38bb1d1931d"

fetch_pinned "flat200-479.tar.gz" \
  "https://www.cs.ubc.ca/~hoos/SATLIB/Benchmarks/SAT/GCP/flat200-479.tar.gz" \
  "a27f57132377dc6be4fd11a938c78e6ec245e65fb33fa7a86579ef986c7c242b"

fetch_pinned "logistics.tar.gz" \
  "https://www.cs.ubc.ca/~hoos/SATLIB/Benchmarks/SAT/PLANNING/Logistics/logistics.tar.gz" \
  "dcd3b7abfcf25ddf264d46b6ed95ec597eefcdcad88659877812a427c1c576af"

fetch_pinned "bmc.tar.gz" \
  "https://www.cs.ubc.ca/~hoos/SATLIB/Benchmarks/SAT/BMC/bmc.tar.gz" \
  "5bda83de61aaa4f7fca7123b259c5d3fc0d6dfe8a22afdf3f09c7530ba3f5330"

fetch_pinned "pigeon-hole.tar.gz" \
  "https://www.cs.ubc.ca/~hoos/SATLIB/Benchmarks/SAT/DIMACS/PHOLE/pigeon-hole.tar.gz" \
  "092c4682d1a9d25451e8661af0afa3635943173b07164db495f4f0e11e806ee0"

fetch_pinned "parity.tar.gz" \
  "https://www.cs.ubc.ca/~hoos/SATLIB/Benchmarks/SAT/DIMACS/PARITY/parity.tar.gz" \
  "d18ef13699ec3aafe0e70861fc1b9316205a6264c818cf2f69ebf3478534ba4f"

# SAT held-out archives (used only by sat holdout manifests unless explicitly requested).
fetch_pinned "uf200-860.tar.gz" \
  "https://www.cs.ubc.ca/~hoos/SATLIB/Benchmarks/SAT/RND3SAT/uf200-860.tar.gz" \
  "e9555c366352154b892db52bc40a78b0f9d9cafba014375e77a7f3e7768ed72f"

fetch_pinned "uuf200-860.tar.gz" \
  "https://www.cs.ubc.ca/~hoos/SATLIB/Benchmarks/SAT/RND3SAT/uuf200-860.tar.gz" \
  "c0cee6ad2a35bc24d9ff02e87fbb6008919a7e4fe6bc98dad12e9379edae03fd"

fetch_pinned "flat150-360.tar.gz" \
  "https://www.cs.ubc.ca/~hoos/SATLIB/Benchmarks/SAT/GCP/flat150-360.tar.gz" \
  "c97a2fac40bfd9a6e379397acb46eb3d74fddc791fafb48b0bd49af5278a9891"

fetch_pinned "ais.tar.gz" \
  "https://www.cs.ubc.ca/~hoos/SATLIB/Benchmarks/SAT/AIS/ais.tar.gz" \
  "b0b13d9ffd5c645ade40c9e5293ab5522ca57a09f198f0700acec9b71b4b4659"

fetch_pinned "QG.tar.gz" \
  "https://www.cs.ubc.ca/~hoos/SATLIB/Benchmarks/SAT/QG/QG.tar.gz" \
  "6b8153ace76d0c0f042ce061360ebd40cdf67429b1477ffbdac631c2e9cc4207"

fetch_pinned "blocksworld.tar.gz" \
  "https://www.cs.ubc.ca/~hoos/SATLIB/Benchmarks/SAT/PLANNING/BlocksWorld/blocksworld.tar.gz" \
  "f1f2e630f84975857bec6661a459e3bf1220de857fe3b487bcfe1ef8a93ac3a2"

fetch_pinned "hanoi.tar.gz" \
  "https://www.cs.ubc.ca/~hoos/SATLIB/Benchmarks/SAT/DIMACS/HANOI/hanoi.tar.gz" \
  "bc025d53024d946c0265afa6906d6b4b30145f1f449ea1d0b12597c0e8d75ac9"

fetch_pinned "inductive-inference.tar.gz" \
  "https://www.cs.ubc.ca/~hoos/SATLIB/Benchmarks/SAT/DIMACS/II/inductive-inference.tar.gz" \
  "862f8d1b23e062161f7cc630b4c835f0c851c19b97ef6563674c0cae2bb32f52"

fetch_pinned "jnh.tar.gz" \
  "https://www.cs.ubc.ca/~hoos/SATLIB/Benchmarks/SAT/DIMACS/JNH/jnh.tar.gz" \
  "f2c41a8f11b017649de32ac7ffa377be8e5cc18d1c8601147ece713a9446d3cc"

fetch_pinned "ssa.tar.gz" \
  "https://www.cs.ubc.ca/~hoos/SATLIB/Benchmarks/SAT/DIMACS/SSA/ssa.tar.gz" \
  "cea3458ff3dcdd757a7997c72da0ab97852cd94aa9fd2ca133262932a68b9b5f"

fetch_pinned "bf.tar.gz" \
  "https://www.cs.ubc.ca/~hoos/SATLIB/Benchmarks/SAT/DIMACS/BF/bf.tar.gz" \
  "8a100ce6753ec4da9068f3915e63b7b95719c468c46cd78b0c9140d7acda5b4d"

fetch_pinned "dubois.tar.gz" \
  "https://www.cs.ubc.ca/~hoos/SATLIB/Benchmarks/SAT/DIMACS/DUBOIS/dubois.tar.gz" \
  "c0ffe431d4b3fc69226f5f5e0444068d5619642f18f8e4f8c8023c24c9ef263c"

fetch_pinned "pret.tar.gz" \
  "https://www.cs.ubc.ca/~hoos/SATLIB/Benchmarks/SAT/DIMACS/PRET/pret.tar.gz" \
  "22719743d775f844c73d51b5255c6945ac77c86b6e9205aa718d714ce0006ef2"

# SAT-Competition Anniversary Track 2022 sgen family (GBD content-addressed hashes)
fetch_pinned "s57-100.cnf.xz" \
  "https://benchmark-database.de/file/a03161dfe27323ee20614f27d8a803db?context=cnf" \
  "310f2dec887ae4b813c1749f09f789fdea10defb49c50c3e962d30a620e8b376"

fetch_pinned "s61-100.cnf.xz" \
  "https://benchmark-database.de/file/448d8ea47bcbb93c53f0d47f9a0f1535?context=cnf" \
  "ac2b4734d21552dd289e601b3667b44925cd69487a8a14ce867f12c61e49d1ce"

fetch_pinned "sgen1-sat-100-100.cnf.xz" \
  "https://benchmark-database.de/file/c12d5e3213fbe4071aa8a64618c67445?context=cnf" \
  "15c58dee6d0c58e35de940b729af6e95469329ec90463bf28aacb336116dc24e"

fetch_pinned "sgen1-sat-120-100.cnf.xz" \
  "https://benchmark-database.de/file/c31f64e36934747378efbea57f27b8ef?context=cnf" \
  "cb79e32b20db8d7775e9d613dc5b9d486baf0eb884a0dc9a62d824e28f9e4539"

fetch_pinned "sgen1-unsat-73-100.cnf.xz" \
  "https://benchmark-database.de/file/1fdc28d676358b7e66bdf072dbbdba0b?context=cnf" \
  "106a448fdd08730f5bc4e545622c2c1cefdf257b1994d41d802de221d63b1977"

echo "==> Fetching pinned SNAP graph datasets"
fetch_pinned "ca-GrQc.txt.gz" \
  "https://snap.stanford.edu/data/ca-GrQc.txt.gz" \
  "a254442cdf5d684712578b630c2e0d7543518ab154ef2341cabb607572ce7230"

fetch_pinned "soc-Epinions1.txt.gz" \
  "https://snap.stanford.edu/data/soc-Epinions1.txt.gz" \
  "69a2dab71fa5e3a0715487599fc16ca17ddc847379325a6c765bbad6e3e36938"

fetch_pinned "web-Stanford.txt.gz" \
  "https://snap.stanford.edu/data/web-Stanford.txt.gz" \
  "49bfc0e366c3028dbd84e8557b09287cbd61051bde29d160c277688c727cb679"

echo "==> Fetching pinned SWI-Prolog/bench (van Roy / Warren classic suite)"
fetch_pinned "swi-bench-d7109d77.tar.gz" \
  "https://github.com/SWI-Prolog/bench/archive/d7109d7704c1e1b0831ae06bcafff16e22add696.tar.gz" \
  "7d7024c11c60e31357a481c03642ed2b6f5b6d557b1f5ff18546326e0d8084cc"

echo "==> Fetching pinned Souffle benchmark suite"
fetch_pinned "souffle-bench-acd6b9ec.tar.gz" \
  "https://github.com/souffle-lang/benchmarks/archive/acd6b9ec5043109fc1e6674e759a86164634e70b.tar.gz" \
  "89c226c5cd401802b9fdc75d681b098571e8e499a5e2cb816ec0a4498b8453df"

echo "==> Fetching pinned MiniZinc Challenge (2022-2025) benchmark archives"
fetch_pinned "mznc2022_probs.tar.gz" \
  "https://www.minizinc.org/challenge/2022/mznc2022_probs.tar.gz" \
  "69bcca556430e9d264cc0be71eeff9bde5e10ee7f48a681642cf4712ec47b535"

fetch_pinned "mznc2023_probs.tar.gz" \
  "https://www.minizinc.org/challenge/2023/mznc2023_probs.tar.gz" \
  "446e2bb2738debc5eedd77c4e04ea626afeacd17eec01fb510eb962a60c2be8f"

fetch_pinned "mznc2024_probs.tar.gz" \
  "https://www.minizinc.org/challenge/2024/mznc2024_probs.tar.gz" \
  "eed81fc24d43488d013145345fe53b9db792fb9d1fbe419f6ed9512d6bdda715"

fetch_pinned "mznc2025_probs.tar.gz" \
  "https://www.minizinc.org/challenge/2025/mznc2025_probs.tar.gz" \
  "6ee42441936b7c301c554fbb2cd9e726bba67fb9c3fed003f64b6c0d00d99945"

echo "==> Unpacking and preparing manifests in ${DATA_DIR}"
"$PYTHON" "${SCRIPT_DIR}/prepare_data.py" --archives "$ARCHIVES" --data-dir "$DATA_DIR"
