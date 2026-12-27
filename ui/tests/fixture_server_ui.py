# Build the production mode-list constructor and dialog statements verbatim,
# without linking stock player, network or filesystem side effects.
from pathlib import Path
import re
m=Path("../modes.c").read_text()
s=Path("../server_preview_ui.h").read_text()
def segment(src,a,b):
    start=src.index(a)
    return src[start:src.index(b,start)]
def fn(src,name):
    match=re.search(r"^(?:static )?(?:void|int) "+name+r"\([^\n]*\)\s*\{[\s\S]*?^\}",src,re.M)
    if not match:raise ValueError(name)
    return match.group()
parts=[segment(m,"typedef struct { int action;","/* OUTPUT-ROUTE-BEGIN */"),
       fn(m,"mark_selected_mode"),
       "static void mark_selected(void){ mark_selected_mode(mode_row(0)); }",
       fn(m,"mark_pending"),fn(m,"modes_create"),fn(s,"sp_battery_heading"),
       "static void fixture_dialog_open(void){\n    uint32_t now=lv_tick_get();\n"+segment(s,"    const ui_dialog_cfg_t cfg=","\n    mark_pending(mode_row(0x302));")+"\n}",
       "static void fixture_choice_open(void){\n"+s[s.index("    ui_dialog_t d=ui_dialog_menu_create(lv_layer_top());sp_choice=d.scrim;"):s.rindex("    ui_dialog_finalize(&d);")+len("    ui_dialog_finalize(&d);")]+"\n}",
       "static void fixture_dialog_update(void){\n    int restoring=0;enum sp_state before=SP_STARTING;\n"+
       segment(s,"    if(sp_status){","\n    if(!sp_worker_live()&&!sp_sd)").replace("if(sp_status)","if(sp_status)")+"\n}"]
Path(".touch-build/fixture_server_ui.h").write_text("\n".join(parts)+"\n")
