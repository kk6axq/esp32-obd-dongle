# Web flasher

A static page that installs either firmware from the browser over USB, using
[ESP Web Tools](https://esphome.github.io/esp-web-tools/) (Web Serial; Chrome
or Edge on a desktop).

Published at <https://kk6axq.github.io/esp32-obd-dongle/> by the
`Firmware` GitHub Actions workflow, which builds both firmwares on every push
to `main`, assembles this page with the images, and deploys it to GitHub
Pages. Pushing a `v*` tag also attaches the images to a GitHub release.

```
index.html      the page (source; the firmware list is injected at build time)
make_site.py    copies the page and images into a site directory and writes
                the ESP Web Tools manifests
```

## Trying it locally

Web Serial needs `https` or `localhost`, so serve the assembled site:

```bash
# build one or both firmwares first (see their READMEs), then:
flasher/make_site.py --version dev --out /tmp/flasher-site \
    --leaf-tcu firmware/leaf-tcu/.esphome/build/leaf-tcu/.pioenvs/leaf-tcu/firmware.factory.bin
python3 -m http.server -d /tmp/flasher-site 8000      # open http://localhost:8000
```

The Leaf image for the flasher is built from `leaf-tcu.factory.yaml`, not
`leaf-tcu.yaml`: it carries no Wi-Fi credentials or passwords and is
provisioned over USB after flashing.

## Using it in a fork

Enable Pages in the fork (Settings -> Pages -> Source: GitHub Actions) and
update the repository links in `index.html` and
`firmware/leaf-tcu/leaf-tcu.factory.yaml`.
