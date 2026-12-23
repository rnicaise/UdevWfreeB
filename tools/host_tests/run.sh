#!/usr/bin/env zsh
# Tests sans boîtier : page du portail (Node) et morceaux du firmware compilés
# pour le Mac. À lancer depuis n'importe où : tools/host_tests/run.sh
#
# Le test de migration lit les vrais paquets de build/dfu_packages (dossier
# hors git) : il échoue si ce dossier est absent.
set -euo pipefail

here="$(cd "$(dirname "$0")" && pwd)"
repo="$(cd "$here/../.." && pwd)"
work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT

# --- Portail ----------------------------------------------------------------
awk '/<script>/{f=1;next}/<\/script>/{f=0}f' "$repo/webapp/index.html" > "$work/portal.js"
node --check "$work/portal.js"

# Trame de mesure produite par le code du firmware version 3, relue par la page.
sed -n '/^static void stream_encode_frame/,/^}/p' "$repo/src/v3/main_v3.c" > "$work/stream_encode_frame.inc"
cc -Wall -Wextra -I "$work" -o "$work/test_stream_frame" "$here/test_stream_frame.c"
"$work/test_stream_frame" > "$work/frame.txt"

node "$here/portal_imu_smoke.js" "$work/portal.js" "$work/frame.txt"
node "$here/portal_mig_smoke.js" "$work/portal.js" "$repo/build/dfu_packages"
node "$here/portal_smoke.js" "$work/portal.js"
node "$here/portal_vest_smoke.js" "$work/portal.js"
node "$here/portal_link_smoke.js" "$work/portal.js"

# --- Logique de chute (src/common/fall_detect.c) ------------------------------
sed -n '/^static int vest_axis_code/,/^}/p' "$repo/src/initiator/main_initiator.c" > "$work/vest_axis.inc"
sed -n '/if ((strncmp(cmd, "VEST,ARM,1,", 11) == 0)/,/^    }$/p' "$repo/src/initiator/main_initiator.c" > "$work/vest_cmd.inc"
cc -Wall -Wextra -I "$repo/src/common" -I "$work" -o "$work/test_fall_detect" \
  "$here/test_fall_detect.c" "$repo/src/common/fall_detect.c" -lm
"$work/test_fall_detect"

# --- Liaison vélo -> veste (src/v3/link_proto.c) ------------------------------
cc -Wall -Wextra -I "$repo/src/v3" -o "$work/test_link_proto" \
  "$here/test_link_proto.c" "$repo/src/v3/link_proto.c" -lm
"$work/test_link_proto"

# --- Règles de déclenchement V.01 (src/v3/rules.c) ----------------------------
cc -Wall -Wextra -I "$repo/src/v3" -o "$work/test_rules" \
  "$here/test_rules.c" "$repo/src/v3/rules.c" -lm
"$work/test_rules"
