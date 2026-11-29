#!/usr/bin/env python3
"""Create a sample rasdaemon database (ras-mc_ctl.db layout) for testing.

Contents (deterministic counts, timestamps relative to now):
  - 120 corrected mc_event rows on mc#0csrow#0channel#0/1 (some with err_count 2)
  - 1 uncorrected mc_event row labelled DIMM_B2
  - mce_record: one CPU-cache machine check (non-memory) and one AMD UMC
    machine check that duplicates an mc_event row (the viewer drops it)

Expected viewer output: 121 memory rows; 122 rows with --all.
"""
import datetime
import random
import sqlite3
import sys

MASK64 = (1 << 64) - 1


def signed64(v):
    """SQLite stores 64-bit integers signed, as rasdaemon does."""
    v &= MASK64
    return v - (1 << 64) if v >> 63 else v


def main(path):
    random.seed(7)
    db = sqlite3.connect(path)
    db.executescript("""
    DROP TABLE IF EXISTS mc_event; DROP TABLE IF EXISTS mce_record;
    CREATE TABLE mc_event (id INTEGER PRIMARY KEY, timestamp TEXT, err_count INTEGER, err_type TEXT,
      err_msg TEXT, label TEXT, mc INTEGER, top_layer INTEGER, middle_layer INTEGER, lower_layer INTEGER,
      address INTEGER, grain INTEGER, syndrome INTEGER, driver_detail TEXT);
    CREATE TABLE mce_record (id INTEGER PRIMARY KEY, timestamp TEXT, mcgcap INTEGER, mcgstatus INTEGER,
      status INTEGER, addr INTEGER, misc INTEGER, ip INTEGER, tsc INTEGER, walltime INTEGER, cpu INTEGER,
      cpuid INTEGER, apicid INTEGER, socketid INTEGER, cs INTEGER, bank INTEGER, cpuvendor INTEGER,
      bank_name TEXT, error_msg TEXT, mcgstatus_msg TEXT, mcistatus_msg TEXT, mcastatus_msg TEXT,
      user_action TEXT, mc_location TEXT);
    """)
    now = datetime.datetime.now(datetime.timezone.utc)
    fmt = "%Y-%m-%d %H:%M:%S +0000"
    mc_sql = ("INSERT INTO mc_event (timestamp, err_count, err_type, err_msg, label, mc, top_layer, "
              "middle_layer, lower_layer, address, grain, syndrome, driver_detail) "
              "VALUES (?,?,?,?,?,?,?,?,?,?,?,?,?)")
    for _ in range(120):
        t = now - datetime.timedelta(days=random.uniform(0, 75))
        ch = random.choice([0, 0, 1])
        db.execute(mc_sql, (t.strftime(fmt), random.choice([1, 1, 1, 2]), "Corrected", "",
                            f"mc#0csrow#0channel#{ch}", 0, 0, ch, -1,
                            random.randrange(0x100000, 0x3FFFFFFFF) & ~0x3F, 64, random.randrange(1, 0xFFFF), ""))
    db.execute(mc_sql, ((now - datetime.timedelta(days=3)).strftime(fmt), 1, "Uncorrected", "DRAM ECC error",
                        "DIMM_B2", 0, 2, 1, -1, 0x1A2B3C40, 64, 0, ""))

    mce_sql = ("INSERT INTO mce_record (timestamp, status, addr, misc, bank, cpu, apicid, cpuvendor, "
               "bank_name, error_msg) VALUES (?,?,?,?,?,?,?,?,?,?)")
    db.execute(mce_sql, ((now - datetime.timedelta(days=10)).strftime(fmt), signed64(0x9820000000000135), 0, 0,
                         1, 4, 8, 2, "Instruction Fetch Unit (bank=1)", "L1 ICache data array error"))
    db.execute(mce_sql, ((now - datetime.timedelta(days=2)).strftime(fmt), signed64(0x9C2041000000011B),
                         0x113A76B40, 0, 17, 0, 0, 2, "Unified Memory Controller (bank=17)", "DRAM ECC error"))
    db.commit()
    db.close()


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit("usage: make_sample_rasdaemon_db.py <output.db>")
    main(sys.argv[1])
