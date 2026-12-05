#!/usr/bin/env bash
# Downloads pinned, SHA-256 checksummed standard benchmark instances for LogicAL's head-to-head campaign into
# benchmarks/compete/data/ (gitignored). Idempotent: already-verified archives are reused without re-downloading.
#
# Usage:
#   bash benchmarks/compete/fetch.sh [--smoke] [--data-dir PATH] [--groups LIST]
# LIST is a comma-separated subset of sat,holdout,competition,graphs,large,prolog,datalog,csp.
# The default fetches every group. `make compete` still runs only the main SAT and graph groups.
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
DATA_DIR="${SCRIPT_DIR}/data"
SMOKE=0
# FETCH_GROUPS, not GROUPS: Bash's GROUPS is a read-only array of the user's group ids, and assigning to it is a no-op.
FETCH_GROUPS="sat,holdout,competition,graphs,large,prolog,datalog,csp"
EXPLICIT_GROUPS=0

want() {
  case ",${FETCH_GROUPS}," in
    *",$1,"*) return 0 ;;
    *) return 1 ;;
  esac
}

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
    --groups)
      FETCH_GROUPS="$2"
      EXPLICIT_GROUPS=1
      shift 2
      ;;
    -h|--help)
      sed -n '2,8p' "$0"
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

if want sat; then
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

fi

if want holdout; then
echo "==> Fetching pinned SATLIB hold-out archives"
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

fi

if want sat; then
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

fi

if want graphs; then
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

fi

if want large; then
echo "==> Fetching pinned large SNAP graph datasets"
# soc-LiveJournal1.txt.gz is 259,619,239 bytes (4.8M nodes, 69.0M edges) and is not fetched: the edge list
# plus a residual graph does not fit an 8 GiB machine, and it cannot load under the 4 GiB smoke cap.
fetch_pinned "roadNet-CA.txt.gz" \
  "https://snap.stanford.edu/data/roadNet-CA.txt.gz" \
  "383f7b14424530a9e25c392969a9c19dace32ebcfd141f0967a1433498c2acdd"

fetch_pinned "web-Google.txt.gz" \
  "https://snap.stanford.edu/data/web-Google.txt.gz" \
  "bcac0af0471d749f4a8c010bca92b61cf2868a0570741de06892fc062f265ea6"

fetch_pinned "com-youtube.ungraph.txt.gz" \
  "https://snap.stanford.edu/data/bigdata/communities/com-youtube.ungraph.txt.gz" \
  "dff1b97ba7d2fa9c59884b67dcd2275e717ff9501f86ed82ce6582ed4971f3e0"
fi

if want prolog; then
echo "==> Fetching pinned SWI-Prolog/bench (van Roy / Warren classic suite)"
fetch_pinned "swi-bench-d7109d77.tar.gz" \
  "https://github.com/SWI-Prolog/bench/archive/d7109d7704c1e1b0831ae06bcafff16e22add696.tar.gz" \
  "7d7024c11c60e31357a481c03642ed2b6f5b6d557b1f5ff18546326e0d8084cc"

fi

if want datalog; then
echo "==> Fetching pinned Souffle benchmark suite"
fetch_pinned "souffle-bench-acd6b9ec.tar.gz" \
  "https://github.com/souffle-lang/benchmarks/archive/acd6b9ec5043109fc1e6674e759a86164634e70b.tar.gz" \
  "89c226c5cd401802b9fdc75d681b098571e8e499a5e2cb816ec0a4498b8453df"

fi

if want csp; then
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

fi

if want competition; then
echo "==> Fetching pinned SAT Competition 2022-2024 main/anniversary instances (benchmark-database.de)"
fetch_pinned "sc202x-ba8621490e4e7212fffdb55fb6bd282d.cnf.xz" \
  "https://benchmark-database.de/file/ba8621490e4e7212fffdb55fb6bd282d?context=cnf" \
  "fae2048007425dbaea5e95d8cc1711848d80a181dc9c855ccf53d732d2a33789"

fetch_pinned "sc202x-6868da81c362fe7edb0c8c9c3734f3b1.cnf.xz" \
  "https://benchmark-database.de/file/6868da81c362fe7edb0c8c9c3734f3b1?context=cnf" \
  "0fe2997244436434c281eee043c7fafee12d16366cd0ae7feb4fdaa44d81a4a7"

fetch_pinned "sc202x-82fe0a5b2467d6e5299c315da8b16ec5.cnf.xz" \
  "https://benchmark-database.de/file/82fe0a5b2467d6e5299c315da8b16ec5?context=cnf" \
  "ca326adbc2fe61bbfe28af679bceb546d724d84ed99d6b9e55778dd8388e0fed"

fetch_pinned "sc202x-cb2e8b7fada420c5046f587ea754d052.cnf.xz" \
  "https://benchmark-database.de/file/cb2e8b7fada420c5046f587ea754d052?context=cnf" \
  "61f6956ddf63cd443806094e702713b5c1263c977ad574cc74f0fe2cea684cf4"

fetch_pinned "sc202x-cd72a64e1b857fd30b9ec831cf462bf1.cnf.xz" \
  "https://benchmark-database.de/file/cd72a64e1b857fd30b9ec831cf462bf1?context=cnf" \
  "1156e85912c9e1ec81b1911592f0aa4c196d16ebabf9ff5d5eee325d2e8ed47f"

fetch_pinned "sc202x-d32d87afa368dcdcc2dfef18573e39f4.cnf.xz" \
  "https://benchmark-database.de/file/d32d87afa368dcdcc2dfef18573e39f4?context=cnf" \
  "924f1d6bd5cdcfd1e5b3d5d065142b101460883fcfef98df9bd258bfe48d262d"

fetch_pinned "sc202x-c9f7ca549a6773bea4628e2c66f597c6.cnf.xz" \
  "https://benchmark-database.de/file/c9f7ca549a6773bea4628e2c66f597c6?context=cnf" \
  "a18c5882023694c9c786112f7bfd61a6f146823d1194079dcbc9d0adb30f62d0"

fetch_pinned "sc202x-9cd3acdb765c15163bc239ae3a57f880.cnf.xz" \
  "https://benchmark-database.de/file/9cd3acdb765c15163bc239ae3a57f880?context=cnf" \
  "94e092124c5c13f9b4c5bf1b7f050a2e6aaac3c8e1daa894fb5b387f5074b220"

fetch_pinned "sc202x-0616ca6b1e0ae639d12e19ed310963a9.cnf.xz" \
  "https://benchmark-database.de/file/0616ca6b1e0ae639d12e19ed310963a9?context=cnf" \
  "cd51fe4d271b9fc6cf7c26d5aa198915ea76756f25c9b903c21df8ed7bd4c91d"

fetch_pinned "sc202x-09fb57fff97fc30b723f91d1c80965a6.cnf.xz" \
  "https://benchmark-database.de/file/09fb57fff97fc30b723f91d1c80965a6?context=cnf" \
  "3efe5655dd5ceb0151eddd23ee79cd054f33655249ad6f9aa7e5675f9d039132"

fetch_pinned "sc202x-6e9cae5108bd423666c73aaace197769.cnf.xz" \
  "https://benchmark-database.de/file/6e9cae5108bd423666c73aaace197769?context=cnf" \
  "2957ce44853a4ec6c83d45c3de3d0b63e294afbfd369e08d2f15bba2879eca65"

fetch_pinned "sc202x-f0426369f61595aee97055965ee7e6a3.cnf.xz" \
  "https://benchmark-database.de/file/f0426369f61595aee97055965ee7e6a3?context=cnf" \
  "87b9de49f1bd41545b293252675e85973f25341086b18961bf81322a683ccbc7"

fetch_pinned "sc202x-fb5cf4ad3c46dd294eb8253218524ba6.cnf.xz" \
  "https://benchmark-database.de/file/fb5cf4ad3c46dd294eb8253218524ba6?context=cnf" \
  "c6eddbf6448277f806fbac27f38b67775ea47df4fc291d119fd9420af2322ddc"

fetch_pinned "sc202x-2ad7bdd61a586efb518cc1a175102598.cnf.xz" \
  "https://benchmark-database.de/file/2ad7bdd61a586efb518cc1a175102598?context=cnf" \
  "6d69aff863c028db882d1f07ab6ef0193a918e8903f343c95d60b3f2c1cfe69f"

fetch_pinned "sc202x-1b02025658c2a23e1fd3ce0a9c3633cb.cnf.xz" \
  "https://benchmark-database.de/file/1b02025658c2a23e1fd3ce0a9c3633cb?context=cnf" \
  "55a5a080b6ddc182bc8bed9256afacfca13e5f6deb36394daa5ac4aa3b1799fb"

fetch_pinned "sc202x-8d4b50ec0cf99097e9ab0835937afee5.cnf.xz" \
  "https://benchmark-database.de/file/8d4b50ec0cf99097e9ab0835937afee5?context=cnf" \
  "95b11c4ece1727b5ef1486f093f3237e91cd6717b4ff52ebffb82a59d82c8c4d"

fetch_pinned "sc202x-2748e075d4b636ef260271a35302049b.cnf.xz" \
  "https://benchmark-database.de/file/2748e075d4b636ef260271a35302049b?context=cnf" \
  "de8e8afb9af7251ea4651ac71d1bf6763334b4c4956c8ba338318213888672d8"

fetch_pinned "sc202x-1c35c510ad106bfcdbc76ff49e710ce6.cnf.xz" \
  "https://benchmark-database.de/file/1c35c510ad106bfcdbc76ff49e710ce6?context=cnf" \
  "27851e6c5e2a691606334134aea84ee5e356f7e67dff09237ede84b11a36ba0c"

fetch_pinned "sc202x-2d0c041c0fe72dc32527bfbf34f63e61.cnf.xz" \
  "https://benchmark-database.de/file/2d0c041c0fe72dc32527bfbf34f63e61?context=cnf" \
  "4174d1ca42ca3e2372ffd92a513866294ee49ad5cdd7162deed59f189d5fa888"

fetch_pinned "sc202x-7b48f9354d25521bd542d859c0ecdde9.cnf.xz" \
  "https://benchmark-database.de/file/7b48f9354d25521bd542d859c0ecdde9?context=cnf" \
  "a0251d166e55ee70d53aa7c574af8d9a88628d7881dece21000ef4d451baa7d2"

fetch_pinned "sc202x-d32a1553afeebf44835370c9567b3598.cnf.xz" \
  "https://benchmark-database.de/file/d32a1553afeebf44835370c9567b3598?context=cnf" \
  "a963255d96e2cadd350600a57eeb4d4cd56736a792589fcc55fe6d7d234db286"

fetch_pinned "sc202x-e7736f693835ebec4ced74ad3c146e81.cnf.xz" \
  "https://benchmark-database.de/file/e7736f693835ebec4ced74ad3c146e81?context=cnf" \
  "3a4a117252c4ef500e85bae010b751ee7e57fb8568f241f2fa2b78d9c11a5e58"

fetch_pinned "sc202x-ddd3b43476c18cf483aac233d4dc1c68.cnf.xz" \
  "https://benchmark-database.de/file/ddd3b43476c18cf483aac233d4dc1c68?context=cnf" \
  "443ebce4b56e6b301b4a5dc641ef2aea2491379056da43b07deb50109dae4d6c"

fetch_pinned "sc202x-f296fe701a562022c0de0cf565fbca7d.cnf.xz" \
  "https://benchmark-database.de/file/f296fe701a562022c0de0cf565fbca7d?context=cnf" \
  "9ebcc79c75db4c0d04291b550c35b6c4324b5976d6f86a3f4e361ff41ca6b397"

fetch_pinned "sc202x-e28cf003c086c99f3a3d9a90aebf8ed1.cnf.xz" \
  "https://benchmark-database.de/file/e28cf003c086c99f3a3d9a90aebf8ed1?context=cnf" \
  "c367d985ed4cdc04a26f78aabeba5ede6e13bf5d8555b5afc6ee5a7382497cb7"

fetch_pinned "sc202x-ddb3decfe4a53709806d60535bbb3de8.cnf.xz" \
  "https://benchmark-database.de/file/ddb3decfe4a53709806d60535bbb3de8?context=cnf" \
  "4d8e7e75e6b3aa484e089a4896ba89ac8e2783addeb2453fc527aecc963b5e7d"

fetch_pinned "sc202x-d3529338d35aa27e8024932d3b5f64b5.cnf.xz" \
  "https://benchmark-database.de/file/d3529338d35aa27e8024932d3b5f64b5?context=cnf" \
  "b4a41afd55d97b2db4c5b35bdec2ea60ab8c526a4877f8d66381b94f6c70f2db"

fetch_pinned "sc202x-ad4e151d80c7012d88dd79bcfceaade5.cnf.xz" \
  "https://benchmark-database.de/file/ad4e151d80c7012d88dd79bcfceaade5?context=cnf" \
  "02ab02a729235208ea297116368b8c91ca1cfc6fc5aa6fa8f4dfe6594a26f9c3"

fetch_pinned "sc202x-cfa14a7015b0f7fecd98e898f3c95896.cnf.xz" \
  "https://benchmark-database.de/file/cfa14a7015b0f7fecd98e898f3c95896?context=cnf" \
  "8df7f8994ada614fec17a67db40ece13226b27546c28e4c5845bd0a096f1ce40"

fetch_pinned "sc202x-ef330d1b144055436a2d576601191ea5.cnf.xz" \
  "https://benchmark-database.de/file/ef330d1b144055436a2d576601191ea5?context=cnf" \
  "6ab381008c6a074c69c46f43008b2ea9fe6a2b7807e48d7247ee241062630b16"
fi

echo "==> Unpacking and preparing manifests in ${DATA_DIR}"
if [[ "$EXPLICIT_GROUPS" -eq 1 ]]; then
  "$PYTHON" "${SCRIPT_DIR}/prepare_data.py" --archives "$ARCHIVES" --data-dir "$DATA_DIR" --only "$FETCH_GROUPS"
else
  "$PYTHON" "${SCRIPT_DIR}/prepare_data.py" --archives "$ARCHIVES" --data-dir "$DATA_DIR"
fi
