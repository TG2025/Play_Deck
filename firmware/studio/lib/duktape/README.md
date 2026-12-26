# Duktape 2.7.0

The small JavaScript engine that runs Studio apps. Copied from the official release
(https://github.com/svaarala/duktape/releases/tag/v2.7.0), MIT licence, see LICENSE.txt.

One local change, in `src/duk_config.h`: `DUK_USE_INTERRUPT_COUNTER` and
`DUK_USE_EXEC_TIMEOUT_CHECK` are on, so an app that never finishes gets stopped.
