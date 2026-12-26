# Duktape 2.7.0

The small JavaScript engine that runs Studio apps, from the official release
(https://github.com/svaarala/duktape/releases/tag/v2.7.0). MIT licence, see LICENSE.txt.

The files in `src/` are made by Duktape's own `configure.py` with the settings in `options.yaml`:

- An app function that runs too long gets stopped.
- The engine's built-in objects and strings live in flash. That saves about 55 KB of memory per app, on a chip without PSRAM.
  Side effect: an app can't change built-in objects such as `Array.prototype`.

To make them again you need Python 2.7 with PyYAML, in the unpacked release:

```
python2 tools/configure.py --rom-support --rom-auto-lightfunc --option-file options.yaml --output-directory out
```
