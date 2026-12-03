export function nextDelay(attempt) {
  if (attempt < 2) {
    return 2;
  } else {
    return 4;
  }
}
