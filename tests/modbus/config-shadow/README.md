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
