// encoding/resources/encodings.js, as WPT's encoding/textdecoder-labels.any.js and
// api-replacement-encodings.any.js read it: entry index is the index-th encoding of the table. Each of
// its labels, alone, surrounded by ASCII whitespace and in upper case, makes a TextDecoder of that
// encoding; replacement's labels are a RangeError.
function encodings(data) {
  const all = [];
  for (const group of data) for (const encoding of group.encodings) all.push(encoding);
  return all;
}

export function count(data) {
  return encodings(data).length;
}

export function check(data, index) {
  const { name, labels } = encodings(data)[index];
  for (const label of labels) {
    for (const text of [label, "\t\n\f\r " + label + " \r\f\n\t", label.toUpperCase()]) {
      if (name === "replacement") {
        try {
          new TextDecoder(text);
          return "no error for " + JSON.stringify(text);
        } catch (error) {
          if (!(error instanceof RangeError)) return "threw " + String(error) + " for " + JSON.stringify(text);
        }
        continue;
      }
      const encoding = new TextDecoder(text).encoding;
      if (encoding !== name.toLowerCase()) return JSON.stringify(text) + " gave " + encoding;
    }
  }
  return "ok";
}
