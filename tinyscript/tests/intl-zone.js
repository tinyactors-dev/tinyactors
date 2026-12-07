// Named time zones from the host (intl.timeZone): run with --time-zone-data tests/intl-zones,
// which holds three zones' rules for 2000 to 2030 (tools/intl-time-zone-data.mjs); without it a
// named zone is a RangeError and only UTC, offsets and the Etc/GMT zones are time zones. A name
// is matched ignoring case and resolves to the host's spelling. Prints each result; the expected
// strings are ICU's (Node 26).
export function main() {
  const winter = new Date(Date.UTC(2026, 0, 4, 9, 5)), summer = new Date(Date.UTC(2026, 6, 4, 9, 5));
  for (const zone of ["America/New_York", "Asia/Kolkata", "Europe/Berlin", "europe/BERLIN", "etc/gmt+5"]) {
    try {
      const format = new Intl.DateTimeFormat("en", { timeZone: zone, dateStyle: "medium", timeStyle: "short" });
      const offset = new Intl.DateTimeFormat("en", { timeZone: zone, timeZoneName: "longOffset", hour: "numeric" });
      console.log(format.format(winter), "|", offset.format(summer), "|", format.resolvedOptions().timeZone);
    } catch (error) {
      console.log(zone, error.name);
    }
  }
  console.log(new Intl.DateTimeFormat("en").resolvedOptions().timeZone);
  return 0;
}
