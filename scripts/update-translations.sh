#!/usr/bin/env bash
# Kaynaktaki metinler degistiginde Turkce ceviriyi gunceller.
# Gerekli: Qt6 linguist araclari (lupdate, lrelease) ve python3.
set -euo pipefail
cd "$(dirname "$0")/.."
LUPDATE=${LUPDATE:-lupdate}
LRELEASE=${LRELEASE:-lrelease}
"$LUPDATE" -locations none gui/src gui/include -extensions cpp,h,qml \
  -ts gui/translations/vektorplay_tr.ts -target-language tr_TR
python3 scripts/vektorplay_fill_ts.py gui/translations/vektorplay_tr.ts
"$LRELEASE" gui/translations/vektorplay_tr.ts -qm gui/translations/vektorplay_tr.qm
