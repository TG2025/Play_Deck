# Playdeck Studio

Describe an app, try it on a virtual Playdeck, put it on yours. This folder is everything around the firmware in [`firmware/studio`](../firmware/studio).

| Folder | What's in it |
|---|---|
| [`workflow/`](workflow) | `app-api.md`, the guide Claude writes apps from. `generate.js`, the steps from idea to app. `check.js`, the test every app goes through |
| [`runtime/`](runtime) | The virtual Playdeck for a web page (`fonts.js`, `runtime.js`, `player.js`) and the USB installer (`install.js`) |
| [`examples/`](examples) | Apps to start from |
| [`test/`](test) | Runs every app on the device's engine and on the browser's, and compares the screens |

```
npm install --no-save --prefix studio acorn@8.15.0
node studio/test/run.js
```

How it all fits together: [docs/studio.md](../docs/studio.md).
