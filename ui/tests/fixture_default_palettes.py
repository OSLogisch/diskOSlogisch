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

# Native Home widgets with fixture status text and a synthetic cover.
ui=pathlib.Path("../home.c").read_text()
def segment(a,b):
    start=ui.index(a)
    return ui[start:ui.index(b,start)]
code='#include "home_waveform_icon.h"\n'+segment("static lv_obj_t *make_label(", "void home_set_settings_click_cb")
code+="\nstatic void fixture_home(lv_obj_t *root){\n"
code+=segment("    /* full-screen blurred album backdrop (same image", "    /* Weather line (populated")
code+=segment("    /* search button (top-right)", "    if (theme_trait(THEME_TRAIT_MATRIX_CLOCK)) something_home")
code+=segment("    /* Apply only to filled surfaces", "    lv_async_call(np_fit_async")
code+="}\n"
ui=pathlib.Path("../library.c").read_text()
code+=segment("enum { VIEW_MENU,", "static lv_obj_t *g_title;")
code+=segment("static lv_obj_t *base_row(void){","/* ---- callbacks")
code+="static void fixture_music(lv_obj_t *root){\n"
code+=segment("    g_list = lv_obj_create(root);","    lv_obj_add_event_cb(g_list, list_scroll_cb")
code+=segment("        static const int   CATV[]","    if(g_view==VIEW_HISTORY){")
code+=function("hdr_btn")+"\n"
code+=segment("static lv_obj_t *g_album_bg;", "static void add_album_cover_header")
code+=segment("static void az_btn_cb(", "static void az_show(")
code+="static void fixture_grid(lv_obj_t *root){\n"
code+=segment("    /* alphabet grid overlay */","    /* alphabet hint overlay")+"}\n"
ui=pathlib.Path("../theme_kit.c").read_text()
code+=function("settings_row_finish")+"\n"
ui=pathlib.Path("../screenmgr.c").read_text()
code+='\n#include "menu_backdrop.h"\n'+segment("static unsigned char s_menu_art_opa", "/* Draw the existing Home BMP")
code+=function("menu_art_draw").replace("ui_current_backdrop_src()","&sample_cover_dsc")
ui=pathlib.Path("../settings.c").read_text()
code+="\n"+segment("static lv_obj_t *make_list(lv_obj_t *root){","/* ---- Custom page")
code+="\n".join(line for line in ui.splitlines() if line.startswith(("static const char *const GROUPS[]","#define N_GROUPS ")))
code+="\n"+function("settings_create")+"\n"
code+=segment("static char category_order[","void setlist_refresh(void){")
ui=pathlib.Path("../ui.c").read_text()
pathlib.Path(".touch-build/fixture_header.h").write_text(
    segment("int ui_round_width(int y, int margin){","lv_obj_t *ui_header_cb("))
ui=pathlib.Path("../tools/diskos_artdec.c").read_text()
code+=segment("static const int BLUR_BOXES_S19", "static unsigned char px8").replace("bmalloc(", "malloc(").replace("bfree(", "free(")
pathlib.Path(".touch-build/fixture_browse.h").write_text(code)
