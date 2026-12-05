// url/resources/setters_tests.json, as WPT's url/url-setters.any.js reads it: for each attribute, a
// list of a URL, a new value and the attributes expected once the setter ran. The entries are counted
// across the attributes, in the file's order; the comment is not one.
function entries(data) {
  const list = [];
  for (const name of Object.keys(data)) {
    if (name === "comment") continue;
    for (const test of data[name]) list.push([name, test]);
  }
  return list;
}

export function count(data) {
  return entries(data).length;
}

export function check(data, index) {
  const [name, test] = entries(data)[index];
  const url = new URL(test.href);
  url[name] = test.new_value;
  for (const attribute of Object.keys(test.expected))
    if (url[attribute] !== test.expected[attribute])
      return name + " = " + JSON.stringify(test.new_value) + ": " + attribute + " is " + JSON.stringify(url[attribute]) + ", not " +
        JSON.stringify(test.expected[attribute]);
  return "ok";
}
