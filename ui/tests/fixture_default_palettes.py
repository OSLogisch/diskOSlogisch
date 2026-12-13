# Pull the default palettes directly from production theme.c for the host fixture.
import pathlib,re
src=pathlib.Path("../theme.c").read_text()
out=[]
for name in ("DEFAULT_DARK","DEFAULT_LIGHT"):
    match=re.search(r"static const uint32_t "+name+r"\[THEME_CLR_COUNT\] = \{[\s\S]*?\n\};",src)
    if not match: raise SystemExit("Missing palette "+name)
    out.append(match.group())
pathlib.Path(".touch-build/fixture_default_palettes.h").write_text("\n".join(out)+"\n")
