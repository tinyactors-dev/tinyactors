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
  // Temporal reads the same rules: Berlin's spring-forward gap and fall-back overlap of 2026.
  try {
    const zoned = Temporal.ZonedDateTime.from("2026-03-29T01:30[Europe/Berlin]");
    console.log(zoned.toString(), zoned.hoursInDay, zoned.add({ hours: 1 }).toString());
    console.log(zoned.getTimeZoneTransition("next").toString(), zoned.startOfDay().toString());
    for (const disambiguation of ["earlier", "later"])
      console.log(Temporal.PlainDateTime.from("2026-10-25T02:30").toZonedDateTime("europe/berlin", { disambiguation }).toString());
    console.log(zoned.until(zoned.add({ days: 1, hours: 1 }), { largestUnit: "days" }).toString());
    console.log(zoned.withTimeZone("Asia/Kolkata").toString(), zoned.equals(zoned.withTimeZone("EUROPE/BERLIN")));
    // From the second 02:30 of the overlap, a day on is 24 hours and a day back 25.
    const second = Temporal.ZonedDateTime.from("2026-10-25T02:30+01:00[Europe/Berlin]");
    console.log(Temporal.Duration.from({ hours: 2 }).total({ unit: "days", relativeTo: second }),
                Temporal.Duration.from({ hours: -2 }).total({ unit: "days", relativeTo: second }));
    console.log(Temporal.Now.zonedDateTimeISO("Europe/Berlin").timeZoneId);
  } catch (error) {
    console.log("Temporal", error.name);
  }
  return 0;
}
