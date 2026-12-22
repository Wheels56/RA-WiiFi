#!/bin/bash
# Build and run ca_test.c (Linux/WSL): bash ca_test.sh HOST...
set -e
cd "$(dirname "$0")/../../.."
O=${TMPDIR:-/tmp}/ca_test; mkdir -p "$O"
INC="-Ithird_party/bearssl/inc -Ithird_party/bearssl/src"
if [ ! -f "$O/bear.a" ]; then
  find third_party/bearssl/src -name '*.c' | xargs -P6 -n12 sh -c 'for f; do gcc -O1 -w '"$INC"' -c "$f" -o "'"$O"'/$(echo "$f" | tr / _).o"; done' _
  ar rcs "$O/bear.a" "$O"/*.o
fi
W=wii_module/wiionly
gcc -g -O1 -Wall -fsanitize=address,undefined $INC -I$W $W/test/ca_test.c $W/ra_https.c $W/wo_inflate.c "$O/bear.a" -o "$O/ca_test"
"$O/ca_test" "$@"
