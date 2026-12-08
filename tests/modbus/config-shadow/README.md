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

The non-default firmware build option `config_startup_read=1` is an isolated
read-only candidate. At startup it overlays verified production records in
memory without reading the bench configuration into production or writing the
overlay back to legacy keys. Without a verified production record, the existing
boot settings remain in effect. The candidate cannot be combined with
`modbus_bench=1`. It does not wire any network configuration writer into the
default or candidate build, and is not a field release candidate.

A separate opt-in build `config_production_candidate=1` adds staging and
readback on the native maintenance TCP listener. It is mutually exclusive
with the bench Modbus profile and not enabled in the default firmware.
The host test verifies complete write/readback against the production FlashDB
namespace across database reopen. It does not replace a maintenance-PC write,
an MCU reboot or a physical power-cycle test.
