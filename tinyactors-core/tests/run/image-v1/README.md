# A version-1 image runs

`order.tai` is the image `tests/fixtures/image-v1` keeps: written at
version 1, before the image held a module table. The server reads it as
it is, spawns `order`, adds to its total and pays: the done data is the
total. An image stored by an earlier release keeps working.
