# A version-1 image

`order.tai` is `order.scxml` compiled by `tinyactors compile` at commit
`1380a8a5`, the last before the image's module table (version 2), and
`order.h` the same bytes as a C array (`--emit c`). They are kept as
written then, never regenerated: core's tests, the command line's and
both bindings' open and run them, so an image stored by an earlier
release keeps working.
