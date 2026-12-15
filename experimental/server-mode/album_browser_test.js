/* SPDX-License-Identifier: GPL-3.0-or-later */
'use strict';
const assert=require('node:assert/strict'),fs=require('node:fs'),vm=require('node:vm');
const c=fs.readFileSync('server.c','utf8');
const raw=c.slice(c.indexOf('static const char page[]'),c.indexOf('static int equal_token'));
const html=raw.split('\n').filter(s=>s.startsWith('"')).map(s=>JSON.parse(s.replace(/;$/,''))).join('');
const script=html.split('<script>')[1].split('</script>')[0];
new vm.Script(script); // validate the complete embedded browser JavaScript
const helper=script.split('/* ALBUM_HELPERS_BEGIN */')[1].split('/* ALBUM_HELPERS_END */')[0];
const context=vm.createContext({});
vm.runInContext(helper+';globalThis.api={folderEntries,collectAlbum,parseTagValues,mergeAlbumValues,tagPatch,albumKeys};',context);
const {folderEntries,collectAlbum,parseTagValues,mergeAlbumValues,tagPatch}=context.api;
(async()=>{
    const root=['Album%20%C3%BC'];
    const top=folderEntries('F\t01.flac\nF\tcover.png\nF\tbonus.mp3\nD\tDisc%202\n');
    const list=async p=>{assert.equal(p.join('/'),'Album%20%C3%BC/Disc%202');return folderEntries('F\t02.FLAC\nF\t02.lrc\n')};
    const direct=await collectAlbum(root,false,list,top);
    assert.equal(direct.targets.map(x=>x.join('/')).join('|'),'Album%20%C3%BC/01.flac');
    assert.equal(direct.skipped,1);assert.equal(direct.subfolders,1);
    const both=await collectAlbum(root,true,list,top);
    assert.equal(both.targets.length,2);assert.equal(both.folders,2);
    assert.throws(()=>folderEntries('F\t01.flac\n!\n'),/incomplete/);
    assert.throws(()=>folderEntries('F\t%2e%2e\n'),/Invalid/);
    await assert.rejects(()=>collectAlbum([],true,list,top),/specific/);
    await assert.rejects(()=>collectAlbum(root,true,async()=>folderEntries('!\n'),top),/incomplete/);
    await assert.rejects(()=>collectAlbum(root,false,list,Array.from({length:257},(_,i)=>({type:'F',encoded:i+'.flac',label:i+'.flac'}))),/256/);
    const mixed=new Set();
    let common=mergeAlbumValues(null,mixed,parseTagValues('ALBUM\tShared\nARTIST\tA\nTITLE\tOne\n'),);
    common=mergeAlbumValues(common,mixed,parseTagValues('ALBUM\tShared\nARTIST\tB\nTITLE\tTwo\n'));
    assert.equal(common.get('ALBUM')[0],'Shared');assert(mixed.has('ARTIST'));assert(!mixed.has('TITLE'));assert(!common.has('TITLE'));
    const fields=['TITLE','TRACKNUMBER','DISCNUMBER','LYRICS','ALBUM','ALBUMARTIST','GENRE'].map(key=>({key,cb:{checked:key!=='GENRE',disabled:false},field:{value:key==='ALBUMARTIST'?'A\nB':key==='ALBUM'?'New album':'changed'}}));
    assert.equal(tagPatch(fields,true,encodeURIComponent),'ALBUM\tNew%20album\nALBUMARTIST\tA\nALBUMARTIST\tB');
    assert.match(tagPatch(fields,false,encodeURIComponent),/TITLE\tchanged/);
    fields[4].field.value='';assert.match(tagPatch(fields,true,encodeURIComponent),/^ALBUM\n/);
    assert(html.includes('Edit this album')&&html.includes('Edit song')&&!html.includes('Edit selected FLAC tags'));
    console.log('PASS: embedded browser syntax, album scope/recursion, incomplete/oversized refusal, mixed tags, album field protection');
})().catch(e=>{console.error(e);process.exitCode=1});
