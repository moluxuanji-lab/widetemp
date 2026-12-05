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

This slice does not enable a new network write command, apply staged settings
at startup, migrate existing settings, or remove the legacy JSON path. Empty
storage defaults are not a report of the currently active configuration.
