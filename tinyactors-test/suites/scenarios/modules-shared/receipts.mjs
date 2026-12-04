// Receipt numbers, counted across the image's sessions.
let last = 0;

export function next() {
  last += 1;
  return last;
}
