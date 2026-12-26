# Reverse-engineering tools

Small Python scripts used to study the AudioPCI drivers. They are research aids, not part of the
build. Findings are in [../docs/SYNTH.md](../docs/SYNTH.md).

| Script | Needs | Purpose |
|---|---|---|
| `axp.py` | Python 3 only | PE reader and DEC Alpha AXP disassembler for NT Alpha binaries. Resolves imports, COFF symbols and `ldah`/`lda` address pairs. |
| `x86.py` | `capstone`, `pefile` | x86 disassembly with import and string annotations, and a reference search. |
| `str.py` | Python 3 only | ASCII and UTF-16 strings with file offsets, filtered by a regular expression. |

```
python axp.py eapci40.sys syms "softsyn|EGS_"      # symbols matching a pattern
python axp.py eapci40.sys func EGS_get_program     # disassemble one function
python axp.py eapci40.sys range 0x1F150 0x1F330    # disassemble an address range
python x86.py sbpci.sys dis 0x311A8 200            # disassemble 200 instructions
python x86.py sbpci.sys xref 0x3A1F8               # instructions mentioning an address
python str.py sbpci.sys "waveset|synth"            # matching strings
```

Install the x86 dependencies in a virtual environment: `python -m venv venv`, then
`venv/Scripts/pip install capstone pefile` (Windows) or `venv/bin/pip install ...`.

`verify/` compares parts of the library with the driver's own code, run in the Unicorn emulator;
see its README.

The NT Alpha linker stores symbol values as image-relative addresses, which `axp.py` accounts for.
In the Alpha disassembly, `; name` notes show the symbol or import an address resolves to.
Addresses computed from registers that change inside a loop can be annotated wrongly; check
anything important by hand.
