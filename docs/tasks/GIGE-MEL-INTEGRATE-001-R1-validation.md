# GIGE-MEL-INTEGRATE-001-R1 — Profile SDK package-isolation correction

## Original failure and corrective design

The original campaign (`build/integrate-001/`) remains
**QUALIFICATION_FAILED**, `TERMINAL_QUALIFICATION_EXIT=1`.
It ran commit `0cc681597df92538ab026ea8253feca6606b293a`, tree
`eba2693b14ab58b7c6a0a47ee7c58855596886c3`, on main
`74da88832c249d5275664def9ebbcfa066cdb1e0` (includes PR #95).
The original four package-isolation failures, install inventories, identities
and passing results are retained separately from `build/integrate-001-r1/`.

The original verifier, extracted from that commit, reproduced both
`installed-text` failures on the retained GCC Debug installation. The installed
headers in each of the four failing prefixes compare byte-for-byte with the
candidate. The full case-insensitive `aravis` inventory is:

| Installed header | Line | Reference and meaning |
| --- | ---: | --- |
| `include/gige_mel/profile/profile_module.hpp` | 16 | `inline constexpr std::uint32_t aravis = 1;` — SDK-independent module selection bit. |
| `include/gige_mel/profile/profile_module.hpp` | 29 | `std::uint32_t compatible_backends;  ///< Nonzero subset of aravis and pleora bits; explicit promises only.` — descriptor compatibility explanation. |
| `include/gige_mel/profile/mono_free_running.hpp` | 22 | `inline constexpr std::string_view profile_name = "aravis-mono8-free-running-v1";` — historical diagnostic identifier. |

The old check stopped at the first match in each file, so it did not report
line 29. None of these matches is an SDK dependency. The correction consumes
each exact approved line at most once, only in its canonical regular header
after the normal file validation. It checks all other matches, even on the
same line or after permitted metadata. No header, package, or class of
comments is exempt. The Aravis/GLib dependency, symbols, cache, artifact,
traversal, binary, symlink and installed-consumer checks are unchanged.