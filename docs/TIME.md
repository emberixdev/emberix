# Ember Time

Your idea: no Unix time, every unit has its own variable. That is `struct ember_date`
(year, month, day, hour, minute, second, nanosecond, weekday, utc_offset_min). One thing stays hidden underneath:
`struct etime`, an exact count of seconds plus nanoseconds since 2000-01-01 00:00:00 UTC. It is signed 64-bit, so
there is no 2038 problem and dates before 2000 work. Reason for keeping it: "90 days from now", "which came first" and
"how long between" are plain integer math on one counter, and wrong on separate fields (months have different
lengths). Apps and users only ever see the fields; the counter is the kernel's private storage.

- Calendar: proleptic Gregorian, no leap seconds (a day is always 86400 s).
- Zones are a view: `etime_to_date(t, offset_minutes)`. The stored instant has no zone.
- `etime_add_months` clamps (Jan 31 + 1 month = Feb 28/29). `etime_from_date` refuses impossible dates.
- Boot: CMOS RTC read (taken as UTC; QEMU does this, some real PCs keep local time), monotonic clock from the TSC
  with 24.40 fixed-point scaling (no division on the hot path).
- Checked against Python's `datetime` for 300+ dates (`tests/gen_etime_vectors.py`), every day from year -1000 to 4000
  round-trips.
