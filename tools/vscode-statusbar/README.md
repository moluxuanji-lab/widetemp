# Widetemp build buttons (local extension draft)

Open the **Widetemp repository root**. A source file under the Qt desktop,
application, or Bootloader directory shows **Build [target] ([toolchain])**
on the left of the status bar. Click it to build the current target. The
adjacent ellipsis offers Rebuild, Clean, and GCC/Keil for the embedded targets.
The default is GCC; the two embedded targets remember their selections
separately for this workspace. Qt always uses Qt. Changing the toolchain does
not start a build. Clean requires an explicit confirmation.

Root-level files, unrelated files, unsaved untitled editors, multi-root
windows and Restricted Mode do not choose a target. The extension does not
create tasks or start a shell. It only dispatches an existing, uniquely
matching folder task from the 15 visible build operations (five additional tasks are hidden). It never starts
a debug session or writes a board. F5 is unchanged.

## Preview without a global install

Place this directory at tools/vscode-statusbar in a disposable copy containing
the matching tasks.json with 15 visible operations.
From that copy's repository root, in PowerShell:

    $review = Join-Path $env:TEMP ("widetemp-vscode-preview-" + [guid]::NewGuid())
    code --new-window --skip-add-to-recently-opened --user-data-dir "$review\data" --extensions-dir "$review\extensions" --extensionDevelopmentPath "$PWD\tools\vscode-statusbar" "$PWD"

This is a separate Extension Development Host, not an installation in the
normal profile. The extension adds two controls without hiding or changing any
existing status-bar item. The empty extension directory also means other extensions
in the normal profile will not appear in this preview. Trust only your own
known disposable copy in this preview; do not disable Workspace Trust.

Do not use this preview to evaluate the ordinary profile's existing status bar.
Take that inventory separately in the ordinary Widetemp window without hiding or
reconfiguring any item. VS Code source stores generic status-bar hidden entries
at profile scope, not per workspace; extensions can supply separate settings.
A Windows GUI run should verify these display conditions against its actual
installed version and not infer labels from another profile.

## Tests and acceptance

Run node --test test/statusbar.test.js in this directory (no dependency
install). The mock exercises menu clicks, the existing Tasks API contract,
trust and target switching, confirmation, and duplicate prevention. It does
not replace a real Windows Extension Development Host test.

Historical fixture (R4, 0570941c9a3982e8b0969e8156d6c16777fea75a). The notebook's Windows VS Code 1.150.0 fixture verified three clicked task
routes (Qt, Firmware Keil, Bootloader GCC), that selecting Keil did not start a
task or change Bootloader's selection, and that the buttons disappear in the
root README. Its test tasks printed their route without running a compiler.
Actual product builds through these buttons remain a separate test.

In Windows, verify source-file switching (Qt, Firmware, Bootloader), root
README and external/no-editor cases, GCC/Keil selection (neither switch runs
a task), visible build terminal, repeat-click blocking, and that Clean
cancels before any task launch. Use a disposable checkout for a confirmed
Clean. Confirm that F5 still shows the ordinary repo launch options. Do not
select a hardware debugger or download configuration for the button test.

References: https://code.visualstudio.com/api/references/vscode-api
and https://code.visualstudio.com/api/extension-guides/workspace-trust .
