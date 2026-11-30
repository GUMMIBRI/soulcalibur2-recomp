# Repeated PS5 test reporting

The Xbox build keeps six run logs beneath the installed USB app, in
`/mnt/usbN/homebrew/Soulcalibur II/reports/slot-0.log` through `slot-5.log`.
The startup logger takes a process-lifetime lock, creates unused slots
exclusively, and then replaces the slot with the oldest generation. It writes
the complete header to an exclusively created staging file before replacing
an occupied slot. USB regular files can report a link count of zero. A staging
file left behind by an interrupted rotation is preserved for review.
If rotation setup fails, it tries to create an unused slot exclusively. That
report has generation zero and records the failed setup operation and status.
It can be reclaimed after private archival and coordinated cleanup. When no
slot is available, the game continues without a diagnostic sink. Existing
legacy reports and `startup.log` remain available for collection.

Before CRT initialization the report records its slot, generation, run token,
PID, embedded build token and safe app/imported-function address values.
Sequence numbers describe observations across threads. No live instructions
are read.
The token hashes frozen objects, archives, ordered link options, linker and
identity-compiler binaries plus tool source. Commit is an annotation for a
possibly dirty tree; exact ELF/SELF hashes remain authoritative. The generated
identity object is excluded from its own input manifest. Link, conversion,
package and upload receipts carry and verify the token. Its bytes must be in
readable non-executable data, not execute-only code.

Each run file is capped at 2 MiB, including a 16 KiB reserve for fatal reports.
Routine logging emits a single marker when it reaches its limit. GPU diagnostics
also apply their own record budgets. Genuine exceptions and original
termination behavior are preserved.

## Best-effort fatal capture

After CRT setup, a default-only POSIX observer attempts SIGSEGV/SIGBUS/SIGFPE
registration. Custom/ignored dispositions and existing alternate stacks are
preserved. SIGILL remains untouched because the selected SDK does not establish
reset-on-catch semantics for it. Registration and availability are logged.

When a synchronous fault reaches this observer, manual bounded output goes to
the preopened run file: signal, siginfo fields and 256 bytes of the OS-supplied
context. The handler stores bytes without interpreting the layout. No
allocation, SDL logging, unwinding, stack walking or instruction-byte reads occur
inside the handler. Default refault/system termination remains in place.

The offline collector decodes complete, internally consistent x86 page faults
in build-identified runs using the native PS5 context layout. The saved
instruction address matched the console's menu-crash dialog at 0x100026ca76
in an archived SC2 report. Symbol and caller attribution still require module
mapping and separate evidence. [Pinned XPSemu reference](https://github.com/ZiZc3/XPSemu/blob/4173cac4e1ee1a80d7543bacf7ff6194f6f3c195/ui/xemu-os-utils-ps5.c#L169-L175)

SYSTEM_XO_VIOLATION may bypass POSIX delivery. Exact OS dialog text/numeric
codes and capture of every worker/asynchronous fault are NOT guaranteed. If no
fatal observation arrives, the last completed checkpoint is still useful.
Absence of a shutdown marker alone does not prove a crash.

## Collection and owner-authorized cleanup

### Character-select freeze checkpoints

The PS5 presenter can publish atomic render-owner checkpoints around shader
lookup, draw preparation, buffer uploads, draw encoding, command submission
and swapchain acquisition. Nested scopes restore the outer operation; returned
operations advance the sequence. Object fields are numeric values, never
dereferenced to identify native code or resources.

A separate observer samples every250ms and emits one `render-progress` record
when a coherent checkpoint remains unchanged for at least2seconds. It uses the
existing per-run sink independently of normal render/GPU logging budgets.
The next diagnostic revision also acknowledges worker entry and its first
completed delay before requiring a coherent snapshot. A one-second snapshot
heartbeat distinguishes continuing render progress from an unchanged phase;
one rejected-snapshot marker records that the observer woke but could not
obtain a coherent sample. Thread construction alone does not prove the worker
ran. First-wake elapsed ticks and raw sequence are unqualified scalar
observations, not a coherent render snapshot.
The rendering thread performs no checkpoint formatting or file I/O. Heartbeats
and distinct long stalls can produce further records up to the per-run cap.
No record is guaranteed if the process or observer also stops.

An unchanged checkpoint indicates absent observed progress, not a diagnosed
hang, GPU completion or API success. `phase` and `object_value` describe the
current operation; completed-operation result annotations are meaningful only
when explicitly marked valid. Idle time with no active phase can also report.
The observer starts after device/resources initialize and joins before SDL
teardown. Background shader precompilation does not publish into this
single-writer checkpoint state.

### Character-select boundary and native sort diagnostics

`select-boundary-r1` records flush, swapchain acquisition and submit entry
and return for the first 32 presents of each observed scene-6 epoch, then
every 32nd present. The first SDL submit and swapchain failures are recorded
even outside that cadence. A successful submit is a CPU API return and does
not certify GPU completion. An acquired swapchain result with no image is
separate from an API failure. An unmatched entry brackets the last observed
call, with other threads still able to fault concurrently.

The presenter owner and shader precompile worker request the thread names
`SC2-present` and `SC2-shader`. The report records those requests and when
the worker finishes its normal precompile body. The OS may show a different
name, and returning from the worker body precedes TLS destruction.

The startup `native-sort-abi` canary uses two dummy elements and the actual
imported `qsort_s`. Its comparator only checks which argument contains its
known context pointer. Context-last agrees with the linked SDK adapter.
Context-first establishes an ABI mismatch and calls for tracing or correcting
the adapter. A missing callback or inconsistent result leaves the ABI
unresolved. The canary does not identify which native sort callers ran during
gameplay. These diagnostics leave the guest and GPU submission paths intact,
though the extra synchronous report writes can affect timing.

Local plan, no network:

```powershell
python tools/ps5_collect_reports.py
```

After testing, collect diagnostic reports and create private summaries/notes:

```powershell
python tools/ps5_collect_reports.py --execute --app "/mnt/usb0/homebrew/Soulcalibur II"
```

For cleanup, select exact filenames from a previously reviewed private archive.
Hold the coordinated USB slot and confirm the games are closed before running
the command. Keep the title closed until cleanup finishes. The runtime lock
serializes logger instances. It does not interlock with the file manager.

```powershell
python tools/ps5_collect_reports.py --execute --games-closed --clean-pulled `
  --app "/mnt/usb0/homebrew/Soulcalibur II" `
  --consumed-from "C:/SC2/private/<reviewed-archive>" --consumed-file slot-2.log
```

Cleanup rearchives only matching evidence before deleting an explicitly
selected report. It checks the reviewed archive, the new archive, a bounded
remote read and remote listing metadata. Changed, partial and unselected
reports remain on the console. The cleanup scope covers individual run logs.

SUMMARY.json records build IDs, stages, observed main-return status, file
changes and cleanup outcomes. TEST-NOTES.txt is available for mode, action and
human-visible outcome. Keep full logs and context in private archives outside
Git and release payloads. Use positive generations for normal slot ordering.

The per-run `arena` summary gives the first guest mesh return, counts by
trace scope, the last 16 arena records, and the first explicit preparation,
present or submission error when one is recorded. Match the run's build ID
before interpreting it. The absence of an arena marker or a fence observation
does not establish a crash. The raw slot log retains the full sequence.

The per-run `cpu_spans` summary records CPU operations rejected by the span
guard. It retains the first rejection and the last eight complete records.
`denied` identifies a rejected address range or permission check. `unverified`
means the memory query could not establish permission. Neither status proves
that the operation occurred or that it caused a crash. These checks and their
bounded failure reports are independent of normal trace budgets.
