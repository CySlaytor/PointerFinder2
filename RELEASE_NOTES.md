# Pointer Finder v2.2.0 - Release Notes

This version brings major workflow improvements to the **Dissect Structure Workspace**, including undo/redo history, live value decoding, change flashing on RAM refresh, a dedicated array definition dialog and full-note searching, along with expandable scan slots and trigger converter updates.

---

## What's New

### Dissect Structure Workspace
- **Undo & Redo (`Ctrl+Z` / `Ctrl+Y`)**: Added up to 64 steps of undo/redo history for structure edits, including adding or editing variables and pointers, renaming, changing offsets or sizes, editing value descriptions, defining arrays, removing nodes, and fixing hierarchy. Also accessible from the tree's right-click menu.
- **Unsaved Change Tracking & Batch Saving**: Edits made in the Structure Hierarchy or Code Note panel now stay in memory when switching between addresses, so you won't lose work while browsing other notes. Unsaved notes are marked with `* Unsaved` above the editor and highlighted in amber with an asterisk (`*`) in the address dropdown. Clicking **Save to User.txt** (`Ctrl+S`) saves all pending changes together.
- **Value Display & Hex Toggle**: The **Pointer Val** column in the Structure Hierarchy now decodes values according to each variable's type (8-bit, 16-bit, 24-bit, 32-bit, Float, Bit0–Bit7, Lower4, Upper4) and shows pointers as `->XXXXXXXX`. A new **Hex** checkbox lets you switch variable values between hexadecimal and decimal.
- **Snapshot Change Highlighting**: Clicking **Refresh RAM** now keeps your current scroll position, selection, and navigation history in the Memory Viewer, and briefly flashes changed bytes in green in both the Memory Viewer and the Structure Hierarchy.
- **Read-Only Unicode Tree Preview**: Since Unicode formatting is experimental, checking **Unicode Tree** now switches the Code Note panel to a live, read-only `(Preview Only)` view with box-drawing characters without altering your underlying `+` code note. Unchecking it returns to your editable note, and toggling **Indent Descriptions** updates the output right away.
- **Full-Note Search**: The search box next to **Dissect Address** now searches across the full text of each note, including nested field names, sizes, and value descriptions, in addition to the header and hex address. Its tooltip shows how many notes match.
- **Define Array Dialog**: Selecting a byte range (`Shift + Click` or `Shift + Arrows`) and defining an array now opens a dialog where you can set the offset or base address, total bytes, element stride (with `Flat`, `4 B`, `8 B`, `16 B`, and `32 B` presets), array name, and whether it is an inline array or a pointer to an array, along with a live preview. Defining an inline array over an existing field keeps that field at `+0x00` inside the array.
- **VTable & Pointer Hover Hints**: Likely VTable / pointer slots at the start of documented pointer targets are now highlighted in green in the Memory Viewer, and hovering over any valid pointer address in RAM shows its target (`Target -> 0x... (Double-click / F to follow)`). Array tooltips also display the element number and offset within the element.
- **Offset Editing (`E`) & Bitfield Sizes**: Added an **Edit Offset** dialog (press `E` or right-click) to change the hex offset of one or more selected items, and added a **Bitfields / Nibbles** submenu (`Bit0`–`Bit7`, `Lower4`, `Upper4`, `BitCount`) when double-clicking the Size column.

### State-Based Scanning & Main Window
- **Expandable Scan Slots (Up to 10 States)**: Added a **+1 Slot** button to the State-Based Scan dialog so you can capture up to 10 states instead of being limited to 4. Suggested by [Prims](https://github.com/pr1ms)
- **Game Title in Window Bar**: The main window title that shows the application version and updates automatically with the attached emulator's active window title when you switch games is now restored.

---

## Improvements & Fixes

- **Inline Renaming (`F2` / Double-Click)**: Double-clicking a node's name in the Structure Hierarchy now renames it inline instead of jumping in the Memory Viewer (use `Enter`, `F`, or double-click the metadata columns to follow/navigate).
- **Improved Add Variable / Pointer / New Address Dialogs**:
  - **Add Variable** and **Add Pointer** now show the target scope and let you adjust the hex offset before inserting. Fixed **Add Pointer** occasionally editing an unrelated selected tree item instead of adding at the cursor address.
  - **New Address** now includes a dropdown for single root variables (`8-bit`, `16-bit`, `32-bit`, `Float`, BE variants) alongside standard pointer and `[NxM bytes]` array structures.
  - **Value Descriptions (`D`)** now supports applying descriptions to multiple selected variables at once and adds `+ Bit0..Bit7`, `Clear All`, and `Ctrl+Enter` to save.
- **Memory Viewer Polish**:
  - Center Memory Viewer panel now resizes automatically to fit the active view mode (`8-bit`, `16-bit`, `32-bit`, or `Float`).
  - Added `Shift + Arrow` / `Shift + PageUp` / `Shift + PageDown` keyboard range selection, `PageUp`/`PageDown` scrolling, and ASCII column highlighting for the selected cell.
  - Right-clicking inside an active range selection no longer clears the selection and now includes **Define Array (... bytes)...** in the context menu.
  - Fixed `Left` arrow wrapping incorrectly when moving backwards across memory banks (such as Wii MEM2 to MEM1 or GBA IWRAM to EWRAM).
- **Structure Hierarchy & Code Note Editor**:
  - Added **Expand All**, **Collapse All**, `Ctrl+A` (Select All), and a right-click context menu (`Undo`, `Redo`, `Cut`, `Copy`, `Paste`, `Delete`, `Select All`) in the Code Note editor.
  - Template-inherited array children now show a `[Tmpl]` tag in muted text so they are easy to distinguish from concrete entries.
  - Dissect Structure now saves and restores its window position, size, and maximized state.
- **RetroAchievements Trigger & Hierarchy Fixes**:
  - Copying an RA trigger from the Structure Hierarchy or Memory Viewer now uses the variable's actual size/type (such as `0xH` for 8-bit, `fF` for Float, and bit prefixes) and formats static variables as proper conditions (`0xH...=1`) instead of `I:0x...`.
  - Copying a node as a code note now includes its configured size tag.
  - Fixed **Fix Hierarchy** sorting negative offsets (`-0x04` before `+0x00`) and preserving multiple `|` pipe prefixes on nested arrays inside arrays.
  - Improved scope selection when an address falls inside overlapping structures, and normalized `\r\n` line endings when loading notes from `User.txt`.
- **Code Note Converter**: Added support for float, double, MBF32, and unprefixed 16-bit (`0x`) operands when converting RA triggers to code notes.
