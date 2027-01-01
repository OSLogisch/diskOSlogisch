# Pull the default palettes directly from production theme.c for the host fixture.
import pathlib,re
src=pathlib.Path("../theme.c").read_text()
out=[]
for name in ("DEFAULT_DARK","DEFAULT_LIGHT"):
    match=re.search(r"static const uint32_t "+name+r"\[THEME_CLR_COUNT\] = \{[\s\S]*?\n\};",src)
    if not match: raise SystemExit("Missing palette "+name)
    out.append(match.group())
# Use the game's production palette and weighted faces in the screenshot test.
out.append('#include "blackjack_type.h"')
for name in ("theme_blackjack_color","theme_blackjack_font"):
    match=re.search(r"^[^\n]*\b"+name+r"\([^\n]*\)\s*\{[\s\S]*?^\}",src,re.M)
    if not match: raise SystemExit("Missing theme function "+name)
    out.append(match.group())
pathlib.Path(".touch-build/fixture_default_palettes.h").write_text("\n".join(out)+"\n")

# Extract the actual overlay builder and drawing/animation functions rather
# than maintaining a second implementation in the screenshot fixture.
ui=pathlib.Path("../ui.c").read_text()
def function(name):
    m=re.search(r"^(?:static )?(?:void|int) "+name+r"\([^\n]*\)\s*\{[\s\S]*?^\}",ui,re.M)
    if not m: raise SystemExit("Missing production immersive function "+name)
    return m.group()
names=("style_text","fsart_set_visible","fsart_metadata_apply","fsart_spin_cb",
       "ui_np_immersive_spin","fsart_vinyl_prepare","fsart_vinyl_release","fsart_style","fsart_geometry")
start=ui.index("    /* ---- full-screen album-art overlay (opened from the Options menu) ---- */")
end=ui.index("    apply_accent();",start)
code="\n".join(function(name) for name in names)
code+="\nstatic void fixture_fsart_create(lv_obj_t *scr){\n"+ui[start:end]+"\n}\n"
pathlib.Path(".touch-build/fixture_immersive.h").write_text(code)

# Exercise the production lyrics screen without bringing up network/IPC.
ui=pathlib.Path("../lyrics.c").read_text()
names=("show_timed","lyrics_follow","lyrics_apply_ink","lyrics_create")
pathlib.Path(".touch-build/fixture_lyrics.h").write_text("\n".join(function(name) for name in names)+"\n")
