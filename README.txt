kiosk
=====

windows launcher + payload for the Continuum desktop app (KioskProject).

run
---
double-click KioskProject.exe. it pulls the app payload from
github.com/vuesae/kiosk into %LOCALAPPDATA%\KioskProject and starts the app.
after the first run the files are already there, so it starts straight away.
bump version.txt in the repo to make everyone download the new payload.

files
-----
  KioskProject.exe      bootstrapper (this repo's downloader, ~80 kB)
  version.txt           bump to trigger a re-download
  manifest.txt          payload parts: "<path> <bytes>" per line
  parts/payload.zip.*   zip of python\ + app\ + README.txt, split < 40 MB
  src/kiosk_boot.c      bootstrapper source
  src/miniz.c/.h        zip reader (MIT, see src/LICENSE)
  src/LICENSE           miniz license

what the payload contains
-------------------------
  python\    private Python 3.12 (embed) + PySide6 6.9.3, numpy, pillow,
             opencv (video backgrounds), cryptography, requests
  app\       Continuum app source — uses free claude.ai accounts
             (sessionKey cookie, stored encrypted); no API keys
  README.txt

data is stored in %USERPROFILE%\.continuum (outside the extracted folder),
so updates never touch your conversations or settings.

rebuild the payload after changing app\ or python\
--------------------------------------------------
  zip -r -6 payload.zip python app README.txt
  split payload.zip into parts < 40 MB, regenerate manifest.txt with sizes.

build the bootstrapper
----------------------
  x86_64-w64-mingw32-gcc -O2 -std=c99 src\kiosk_boot.c src\miniz.c ^
      -lwinhttp -s -o KioskProject.exe
