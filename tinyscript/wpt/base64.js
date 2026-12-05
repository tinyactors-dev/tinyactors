// fetch/data-urls/resources/base64.json, as WPT's html/webappapis/atob/base64.any.js reads it: each
// entry is [input, bytes], and atob(input) gives the bytes as a string of code units 0 to 255, or
// throws a DOMException named InvalidCharacterError when bytes is null.
export function check(data, index) {
  const [input, bytes] = data[index];
  let output;
  try {
    output = atob(input);
  } catch (error) {
    if (bytes !== null) return "threw " + String(error);
    if (!(error instanceof DOMException) || error.name !== "InvalidCharacterError" || error.code !== 5)
      return "threw the wrong error: " + String(error);
    return "ok";
  }
  if (bytes === null) return "no error, gave " + JSON.stringify(output);
  if (output.length !== bytes.length) return "length " + output.length + ", not " + bytes.length;
  for (let i = 0; i < bytes.length; i++)
    if (output.charCodeAt(i) !== bytes[i]) return "unit " + i + " is " + output.charCodeAt(i) + ", not " + bytes[i];
  return "ok";
}
