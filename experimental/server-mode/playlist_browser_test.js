/* SPDX-License-Identifier: GPL-3.0-or-later */
'use strict';
const fs=require('node:fs'),vm=require('node:vm'),assert=require('node:assert/strict');
const c=fs.readFileSync('server.c','utf8'),raw=c.slice(c.indexOf('static const char page[]'),c.indexOf('static int equal_token'));
const html=raw.split('\n').filter(x=>x.startsWith('"')).map(x=>JSON.parse(x.replace(/;$/,''))).join('');
const script=html.split('<script>')[1].split('</script>')[0];new vm.Script(script);
const ctx=vm.createContext({TextEncoder});
vm.runInContext(script.split('/* PLAYLIST_HELPERS_BEGIN */')[1].split('/* PLAYLIST_HELPERS_END */')[0]+';globalThis.api={playlistPath,playlistAdd,playlistMove,playlistFile,playlistCheck};',ctx);
const {playlistPath,playlistAdd,playlistMove,playlistFile,playlistCheck}=ctx.api;
const a=['Artist','Album','01%20Song.flac'],b=['Artist','Album','02.mp3'];
let result=playlistAdd([], [a,b,a]);
assert.equal(result.added,2);assert.equal(result.duplicates,1);
const reordered=playlistMove(result.tracks,1,0);
assert.equal(playlistFile('Test ü',reordered).body,'#EXTM3U\n#PLAYLIST:Test ü\nArtist/Album/02.mp3\nArtist/Album/01 Song.flac\n');
assert.equal(playlistPath(['%23Intro.mp3']),'./#Intro.mp3');
for(const p of [['..','x.mp3'],['x%2Fy.mp3'],['%00.mp3'],['x.wav']])assert.throws(()=>playlistPath(p));
assert.throws(()=>playlistFile('bad\nname',[a]));
assert.throws(()=>playlistFile('name',[a,a]));
assert.throws(()=>playlistFile('name',[]));
assert.throws(()=>playlistMove([a],0,1));
assert.throws(()=>playlistAdd([],Array.from({length:1025},(_,i)=>[i+'.mp3'])),/1024/);
assert.equal(result.tracks[0].join('/'),a.join('/'));
(async()=>{
    let calls=0;
    await playlistCheck([a,b],async p=>{calls++;assert.equal(p.join('/'),'Artist/Album');return [{type:'F',encoded:a[2]},{type:'F',encoded:b[2]}]});
    assert.equal(calls,1);
    await assert.rejects(()=>playlistCheck([a,b],async()=>[{type:'F',encoded:a[2]}]),/no longer present/);
    console.log('PASS: playlist draft path safety, M3U8 format, order, duplicates, bounds and current path verification');
})().catch(e=>{console.error(e);process.exitCode=1});
