# GIGE-MEL-SURFACE-MISSION-R1 — Documentation correction and qualification

## Original failure (retained)

The initial candidate was `d005aef6b16f0b0aa43c7c9a5f1adbf62feedbfe`, tree
`e6acd8dd1f607fdad6c375e9c06837ce7393fd06`. The original supervisor exited 1:
`integrity` passed, `documentation` failed, and no subsequent definitive
qualification gate started. The worktree remained clean at the same commit
and tree. The campaign is not a passing qualification.

The complete original `build/surface-mission/` directory was left intact.
These two records are pinned by SHA-256 in the separate R1 evidence directory:

| Original record (relative to `build/surface-mission/`) | SHA-256 |
| --- | --- |
| `candidate/terminal.txt` | `41b235c72aaae686a0a83dac9d0d550393e674705df0532ef64ba2820a9bf118` |
| `candidate/documentation.log` | `d607a9bde3ba8421fbd3276095d6f52766c91650f8dbc91fc1d6ecae7eb7b2c6` |

## Reproduction and narrow correction

On the unchanged original candidate, the existing `docs` target with Doxygen
1.14.0 reproduced the same site-validator error: `md_docs_2qualification-evidence.html:
not all evidence rows rendered with original record links`. The source validator
found 114 valid evidence records, but only 79 appeared in rendered table cells
with their record links. The blank line after the two mission rows ended the
Markdown table; the 35 subsequent rows in that section, starting with
`QE-QA-LIFETIME`, were not rendered as evidence table rows.

R1 removes that one blank line from [the evidence index](../qualification-evidence.md#sdk-free-provider-and-profiles).
The affected table contains 38 contiguous five-column evidence rows. No ID,
entry, historical result, URL or anchor changes. The complete existing `docs`
target and validator then passed: all 114 rows rendered in source order with the
expected original-record links, including both mission rows and all 35 restored
rows. The validated output contained 1,202 HTML pages and 125 source browsers;
internal links, search, navigation and the publication boundary were checked.
The three pre-existing Doxygen warnings are identical after normalizing only
the build directory prefix. No new warnings or validator changes.

The standalone evidence-index, MEL traceability and MEL completeness checks
passed with self-tests and the pinned independent upstream trees (where
applicable). Pinned upstream (120 files), pinned JSON (two files), proprietary
content and whitespace checks passed. Before-and-after logs, results, warning
comparison, link audit and original failure hashes are under
`build/surface-mission-r1/`, separately from the failed campaign.

## Candidate and contract boundary

The R1 correction commit changes exactly `docs/qualification-evidence.md`
(one line removed) and this validation record (added). Its exact commit and
Git tree are captured in `build/surface-mission-r1/corrected-candidate.identity.txt`
and in the definitive campaign's identity records. Before qualification, the
candidate is committed and clean. Executable, build, test registration,
sanitizer, public header, SPI and dependency inputs are byte-identical to the
original mission candidate. Documentation is qualified again on the exact
committed R1 source.

[Track Path C](GIGE-MEL-SURFACE-MISSION-design.md) remains unavailable pending
authoritative upstream semantics. Stack still requires a legitimate source.
Stack LOS3D returns `NotSupported` on a live attachment without retaining the
callback. It returns `Fail` during callback reentry, with unavailable Control,
or after detach. Image/Stack acquisition ownership and buffer lifetime are
unchanged. Existing validators report **94 applicable**, **40/94 (42.6%)
functional**, and **66/94 (70.2%) surface**.

## Definitive corrected-source campaign

Only the separate R1 campaign can qualify the corrected candidate. It uses
fresh build directories and serial gates; the supervisor, campaign log,
per-gate exits, source identities, inventories and terminal status are retained
under `build/surface-mission-r1/`. Native fixtures run with loopback only; no
physical camera is contacted. The instrumented Aravis/GLib lane uses the
existing unsuppressed 15-target matrix and independent verification. Results
are not inferred from the successful focused documentation checks.
