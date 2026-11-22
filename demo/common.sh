# shared helpers for the demo scripts
cd "$(dirname "$0")/.."
ADMIN="bin/storectl -u admin -P admin123"
ALICE="bin/storectl -u alice -P alice123"
BOB="bin/storectl -u bob -P bob123"
stat() { $ADMIN STATS | tr ' ' '\n' | grep "^$1=" | cut -d= -f2; }
say() { printf '\n\033[1m== %s\033[0m\n' "$*"; }
