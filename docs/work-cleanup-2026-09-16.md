# Work-directory cleanup, September 16

Removed 7.64 GiB of allocated work files. `work` fell from 11.13 to 3.50 GiB;
available disk space rose from 1.21 to 6.68 GiB. These are separate measurements:
the filesystem's free-space increase was 5.47 GiB.

Removed completed asset-conversion fixtures, rejected audio staging banks,
superseded ATRAC9 music candidates, extracted source-bank intermediates and
regenerable encoder caches. The redundant FADPCM output banks were verified
SHA-256 identical to the retained selected banks before deletion.

Preserved `work/final/`, current builds and dependencies (including Mono), native
FMOD probes, crash-symbolization ELFs, source code, benchmark logs, screenshots,
save snapshots and the active City validation. All five selected audio banks were
hashed again after cleanup and remain unchanged. No device or Steam files were
deleted.

`work/cleanup-20260916.json` records each removed path, file sizes, reason,
completion status, selected-bank hashes and before/after storage measurements.
The full host asset-conversion fixture must be regenerated before rerunning the
historical handoff script that used it; its validation logs and native comparison
outputs remain available.
