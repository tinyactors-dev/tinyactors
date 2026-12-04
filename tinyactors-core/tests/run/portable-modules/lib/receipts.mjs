// Receipt numbers: the module's state is shared by the image's sessions
// and starts over when the host is restored.
let last = 0;

export function next() {
  last += 1;
  return last;
}
