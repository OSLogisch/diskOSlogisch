# SPDX-License-Identifier: GPL-3.0-or-later
"""Exercise production branches with counted I/O and a synthetic clock."""
from pathlib import Path
import subprocess
import tempfile
import unittest

UI = Path(__file__).resolve().parents[1] / "ui"


def section(file, start, end):
    src = (UI / file).read_text()
    a = src.index(start)
    return src[a:src.index(end, a)]


def check(code):
    with tempfile.TemporaryDirectory() as tmp:
        exe = Path(tmp) / "probe"
        subprocess.run(["cc", "-std=c11", "-D_POSIX_C_SOURCE=200809L", "-Wall", "-Werror", "-xc", "-", "-o", exe],
                       input="#include <assert.h>\n" + code, text=True, check=True)
        subprocess.run([exe], check=True)


class BackgroundWork(unittest.TestCase):
    def test_saved_network_menu_matches_complete_ssids(self):
        check(r"""
        #include <stdio.h>
        #include <string.h>
        struct { int n; struct {char ssid[64];} nets[3]; unsigned char saved[3]; } g_work;
        """ + section("wifi.c", "static int wifi_ssid_decode(", "static int wifi_lease_ready(")
            + section("wifi.c", "static void wifi_mark_saved(", "static void wifi_scan_snapshot(void){") + r"""
        int main(void){
            g_work.n=3;
            strcpy(g_work.nets[0].ssid,"Cafe");
            strcpy(g_work.nets[1].ssid,"Cafe A");
            strcpy(g_work.nets[2].ssid,"Home");
            char rows[]="network id\tssid\tbssid\n1\tCafe\\x20A\tany\t\n2\tHome";
            wifi_mark_saved(rows);
            assert(!g_work.saved[0]&&g_work.saved[1]&&!g_work.saved[2]);
        }
        """)

    def test_station_release(self):
        check("""
        #include <stdint.h>
        struct worker { unsigned health; int hold; };
        static unsigned due(int held,int g_reco_hold,int want,unsigned now){
            struct worker w={now+4999,held}, *state=&w;
            int refresh=0;
            #define wifi_want() want
        """ + section("wifi.c", "    /* Reuse the normal health path", "    if((int32_t)(now-state->health)") + """
            assert(refresh==(held!=g_reco_hold));
            return state->health-now;
        }
        int main(void){
            for(int h=0;h<2;h++)for(int r=0;r<2;r++)for(int w=0;w<2;w++)
                assert(due(h,r,w,UINT32_MAX-4)==(h&&!r&&w ? 0 : 4999));
        }
        """)

    def test_display_does_not_reprobe_lease(self):
        check(r"""
        #include <stdio.h>
        #include <string.h>
        #define WCLI ""
        static int probes,failed;
        static int wifi_lease_ready(const char *s){probes++;return 0;}
        static int run_cap(const char *cmd,char *buf,int cap){
            if(failed)return 0;
            return snprintf(buf,cap,"ssid=Cafe\\x20A\nip_address=192.0.2.1\nwpa_state=COMPLETED\n");
        }
        """ + section("wifi.c", "static int wifi_ssid_decode(", "/* does the list_networks")
            + section("wifi.c", "static int wifi_status_fields(", "static int wifi_proc_find(") + """
        int main(void){
            char s[64],ip[32],buf[2048];
            assert(wifi_status_fields(s,ip,buf,sizeof buf));
            assert(!strcmp(s,"Cafe A")&&!strcmp(ip,"192.0.2.1")&&!probes);
            assert(!wifi_status(s,sizeof s,ip,sizeof ip)&&probes==1);
            failed=1;
            assert(!wifi_status_fields(s,ip,buf,sizeof buf)&&!*s&&!*ip&&!*buf);
        }
        """)

    def test_cover_probe(self):
        check("""
        typedef struct { int picture; } art_resolution;
        static int blocked,suppressed,reads,stats,signatures,depth;
        #define sd_io_begin() (!blocked && ++depth)
        #define sd_io_end() (--depth)
        #define fingerprint(t,k,c) ((void)(k),++stats,0)
        #define source_revision(t,k,v,c) ((void)(v),++signatures,0)
        #define artstore_suppressed(...) suppressed
        #define packed_complete(...) 1
        #define entry_ok(...) 0
        #define resolution_read(k,v,r) (++reads,(r)->picture=1)
        #define artcache_accent_key(p,o,c) (*(o)=*(p))
        """ + section("artcache.c", "int artcache_background_probe(", "int artcache_resolve_if(") + """
        int main(void){
            int a,i; char out=0;
            assert(artcache_background_probe("t",0,&a,&i,&out,1)&&a&&!i&&!reads);
            assert(artcache_background_probe("t",1,&a,&i,&out,1)&&a&&i&&out==1);
            suppressed=1;
            assert(!artcache_background_probe("t",1,&a,&i,&out,1));
            blocked=1;
            assert(!artcache_background_probe("t",1,&a,&i,&out,1));
            assert(!depth&&reads==1&&stats==3&&signatures==3);
        }
        """)
