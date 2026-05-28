#!/usr/bin/env bash
set -euo pipefail

PROJECT_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
VIOLATIONS=0

BANNED_FUNCTIONS=(
    "strcpy|strcat|sprintf|gets"
    "malloc|calloc|realloc"
    "system\(|popen\("
)

echo "=== Banned Function Check ==="

if [ $# -gt 0 ]; then
    FILES=("$@")
else
    mapfile -t FILES < <(find "$PROJECT_ROOT/src" "$PROJECT_ROOT/include" \
        -type f \( -name '*.c' -name '*.h' -name '*.cpp' -name '*.hpp' \) \
        ! -path '*/third_party/*' ! -path '*/vendor/*' ! -path '*/build/*' 2>/dev/null)
fi

for file in "${FILES[@]}"; do
    for pattern in "${BANNED_FUNCTIONS[@]}"; do
        COUNT=$(grep -c "$pattern" "$file" 2>/dev/null || echo "0")
        if [ "$COUNT" -gt 0 ]; then
            VIOLATIONS=$((VIOLATIONS + COUNT))
            echo "  VIOLATION: $file uses banned pattern: $pattern ($COUNT occurrences)"
        fi
    done
done

if [ "$VIOLATIONS" -gt 0 ]; then
    echo "::error::Total banned function violations: $VIOLATIONS"
    exit 1
else
    echo "[OK] No banned function violations found"
    exit 0
fi