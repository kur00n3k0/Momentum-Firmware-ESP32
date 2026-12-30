# Web flasher

A web page that installs the firmware on the T-Embed CC1101 Plus over USB, made with
[ESP Web Tools](https://esphome.github.io/esp-web-tools/):
<https://kur00n3k0.github.io/Momentum-Firmware-ESP32/>

## Try it here

```sh
tools/build.sh board                                    # in the folder of the port, see its README
ninja -C build/board resources
tools/faps.py
cd web_flasher
npm ci --ignore-scripts
./build.py ../build/site --firmware ../build/board --apps ../build/faps/sdcard
python3 -m http.server -d ../build/site                 # http://localhost:8000
```

Browsers allow USB on `https://` and on `localhost` only.

## How it is put together

`build.py` creates the whole web site: the flasher at the top, the [app converter](../app_converter/README.md) in
`apps/`. It takes the files and their offsets from the `flash_args` of the build, checks that they are for the
ESP32-S3 and belong to this port, and writes the manifest for ESP Web Tools and the archive for the microSD card.
The archive has the animations and databases, and the external apps that `tools/faps.py` could build for this firmware.
The version comes from the firmware file.

The workflow `t-embed-cc1101-plus.yml` publishes it after each push to the main branch, once all builds and tests have
passed. So the page always has the firmware of the main branch, there are no releases to make.

| Path | Contents |
| --- | --- |
| `web/main.js` | Shows on the drawn board, its light ring and the sign what the installation does |
| `web/style.css` | The dialog of ESP Web Tools |
| `web/shared/` | Used by the app converter as well: |
| `web/shared/scene.js`, `site.css` | The board, its light, the sign and the look of the pages |
| `web/shared/screen.js` | Draws like the display of the board |
| `web/shared/city.js` | Draws the skyline |
| `web/shared/fonts/` | Dela Gothic One and Chakra Petch, only the characters that are needed. SIL Open Font License |

## Good to know

- ESP Web Tools has no events for its progress. `follow()` in `main.js` reads private fields of its dialog, so check
  that function after changing the version in `package.json`. If the fields are gone, only the drawing stops to follow.
- The manifest turns the search for Improv off. The firmware does not have it, and the request would be typed into its
  command line.
- A new character on the sign or in a heading has to be added to the font file:

  ```sh
  pyftsubset DelaGothicOne-Regular.ttf --unicodes=U+20-7E,U+2019 --text=待機接続消去書込完了失敗変換一部不可 \
      --flavor=woff2 --layout-features='*' --output-file=web/shared/fonts/dela-gothic-one.woff2
  ```
