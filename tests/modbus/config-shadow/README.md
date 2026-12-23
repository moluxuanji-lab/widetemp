# Whole configuration persistence tests

The portable codec and transaction are shared with the MCU source. The FlashDB
adapter reads and writes two versioned keys, protected by the existing parameter
database mutex on the board. A save cannot return success before FlashDB has
stored and verified the complete record. The two keys are logical slots, not
two independent physical erase domains.

The host tests cover logical torn writes and the repository's actual FlashDB
implementation in file mode, including reopen, corruption fallback and leaving
the legacy settings key untouched. File-mode tests are not physical power-cut
tests.

The test and production namespaces use separate versioned key pairs. The
file-mode test verifies that each namespace reopens its own record and that
a damaged test record cannot change production readback.

The normal firmware build loads verified production configuration at startup
and supports whole-configuration write/readback via the native maintenance
listener. No extra firmware build option is needed. Tests use their own key
namespace and the host tests do not replace board or power-cycle verification.

## Abrupt restart tests

On Linux or MinGW with GCC or Clang and Python 3.8+, CTest runs
`widetemp_config_restart`. It uses four 4 KiB sectors. The first case starts
without a saved configuration. The next two overwrite alternate slots. With
197 and 262 previous saves the next write forces garbage collection in this
FlashDB layout. The test fails if those cases no longer erase a sector.

A clean FC16 locates the commit marker. Each child starts with a copy of the
same sector files and exits immediately after a selected file write or erase,
or after writing only 1 through 27 bytes of the 28-byte record. A new process
checks all nine FC03 registers against the prior or committed value, checks
the legacy key, then saves another configuration and reopens it.

CTest (and CI) also runs `widetemp_config_restart_full` (`TIMEOUT 600`) to
exercise a 1 MiB database. You can still invoke it standalone by passing the
built test executable to the runner from this directory. On Windows include the
executable's `.exe` suffix.

```sh
python restart_test.py /path/to/widetemp_config_restart_test --full
```

This 1 MiB run fills 252 sectors with repeated writes to a scratch key.
After 186 configuration saves, the next FC16 triggers GC. Five additional
opaque records are checked byte for byte alongside the legacy key. The files
model completed writes and interrupted record transfers. They do not model
SPI timing, interrupted sector erases, or the flash chip's power loss behavior.
