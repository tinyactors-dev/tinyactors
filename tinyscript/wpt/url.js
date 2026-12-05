// url/resources/urltestdata.json, as WPT's url/url-constructor.any.js and url-origin.any.js read it:
// a string entry is a comment; an object entry is an input and a base (null for none), and either
// failure (new URL throws a TypeError) or the URL's attributes, its origin and searchParams.
export function check(data, index) {
  const entry = data[index];
  if (typeof entry === "string") return "ok";
  const base = entry.base === null ? undefined : entry.base;
  let url;
  try {
    url = new URL(entry.input, base);
  } catch (error) {
    if (!entry.failure) return "threw " + String(error);
    return error instanceof TypeError ? "ok" : "threw the wrong error: " + String(error);
  }
  if (entry.failure) return "no error, gave " + url.href;
  const names = ["href", "protocol", "username", "password", "host", "hostname", "port", "pathname", "search", "hash"];
  if ("origin" in entry) names.push("origin");
  for (const name of names)
    if (url[name] !== entry[name]) return name + " is " + JSON.stringify(url[name]) + ", not " + JSON.stringify(entry[name]);
  if ("searchParams" in entry && url.searchParams.toString() !== entry.searchParams)
    return "searchParams is " + JSON.stringify(url.searchParams.toString()) + ", not " + JSON.stringify(entry.searchParams);
  return "ok";
}
