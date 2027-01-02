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
vm.runInContext(helper+';globalThis.api={folderEntries,collectAlbum,parseTagValues,mergeAlbumValues,tagPatch,tagValidation,albumKeys};',context);
const {folderEntries,collectAlbum,parseTagValues,mergeAlbumValues,tagPatch,tagValidation}=context.api;
(async()=>{
    const root=['Album%20%C3%BC'];
    const top=folderEntries('F\t01.flac\nF\tcover.png\nF\tbonus.mp3\nD\tDisc%202\n');
    const list=async p=>{assert.equal(p.join('/'),'Album%20%C3%BC/Disc%202');return folderEntries('F\t02.FLAC\nF\t02.lrc\n')};
    const direct=await collectAlbum(root,false,list,top);
    assert.equal(direct.targets.map(x=>x.join('/')).join('|'),'Album%20%C3%BC/01.flac|Album%20%C3%BC/bonus.mp3');
    assert.equal(direct.skipped,0);assert.equal(direct.subfolders,1);
    const both=await collectAlbum(root,true,list,top);
    assert.equal(both.targets.length,3);assert.equal(both.folders,2);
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
    const year=[{key:'DATE',cb:{checked:true,disabled:false},field:{value:'2026-12'}}];
    assert.match(tagValidation(year,true,true),/four-digit/);
    assert.equal(tagValidation(year,true,false),'');
    year[0].field.value='2026';assert.equal(tagValidation(year,true,true),'');
    const invalid=[{key:'TITLE',cb:{checked:true,disabled:false},field:{value:'\ud800'}}];
    assert.match(tagValidation(invalid,false,false),/Unicode/);
    assert(html.includes('Edit this album')&&html.includes('Edit song')&&!html.includes('Edit selected FLAC tags'));
    const lib=script.split('/* LIBRARY_HELPERS_BEGIN */')[1].split('/* LIBRARY_HELPERS_END */')[0];
    vm.runInContext(lib+';globalThis.lib={assignReleases,scanMusic,libraryResults,artistNames,releaseKind,albumRelease};',context);
    async function collect(...args){let tracks=[],last;for await(const b of context.lib.scanMusic(...args)){tracks.push(...b.tracks);last=b;}return {...last,tracks};}
    const result=await collect(root,async p=>p.length===1?top:folderEntries('F\t02.FLAC\n'),async p=>parseTagValues('TITLE\tSong\nARTIST\tArtist\nALBUM\tAlbum\n'),()=>true);
    assert.equal(result.tracks.length,3);assert.equal(result.partial,false);
    assert.equal(context.lib.libraryResults(result.tracks,'artist','tracks').length,3);
    assert.equal(context.lib.libraryResults(result.tracks,'absent','tracks').length,0);
    assert.equal(context.lib.libraryResults(result.tracks,'','artists').length,1);
    assert.equal(context.lib.libraryResults(result.tracks,'','albums').length,1);
    assert.deepEqual(Array.from(context.lib.artistNames(['Alice; Bob, Carol','alice'])),['Alice','Bob','Carol']);
    assert.equal(context.lib.releaseKind(['PODCAST']),'podcast');
    assert.equal(context.lib.releaseKind([]),'unclassified');
    assert.equal(context.lib.releaseKind(['album; live']),'album');
    assert.equal(context.lib.releaseKind(['album','single']),'conflict');
    assert.equal(context.lib.releaseKind([]),'unclassified');
    const collab=[{...result.tracks[0],artist:'Alice; Bob',artists:['Alice','Bob'],albumArtist:'Alice',albumArtists:['Alice'],release:'album'}];
    assert.equal(context.lib.libraryResults(collab,'','artists').length,2);
    assert.equal(context.lib.libraryResults(collab,'','albums',false,'album').length,1);
    assert.equal(context.lib.libraryResults(collab,'','albums',false,'single').length,0);

    const episodes=['album','podcast'].map((release,i)=>({...collab[0],release,releaseId:null,path:['Series',i+'.flac']}));
    const podcasts=context.lib.libraryResults(episodes,'','albums',false,'podcast');
    assert.equal(podcasts.length,1);
    assert.equal(podcasts[0].tracks.length,1);
    assert.notEqual(episodes[0].releaseId,episodes[1].releaseId);
    const iwe=Array.from({length:18},(_,i)=>({
        ...collab[0],albumArtist:'Souly',albumArtists:['Souly'],album:"Ich wünschte, es würd' mich kümmern",
        path:['IWEWMK',i<9?'CD1':'Disc%202',i+'.flac'],release:i===17?'single':i===3?'unclassified':'album',
        coverHash:i===17?'2222222222222222':'1111111111111111'
    }));
    context.localStorage={getItem:k=>context[k],setItem:(k,v)=>context[k]=v};
    context.lib.assignReleases(iwe,true);
    const id=iwe[0].releaseId;
    iwe[0].coverHash='0000000000000001';
    iwe[2].albumArtists=[];iwe[2].albumArtist='Guest';iwe[2].album='Unknown album';
    context.lib.assignReleases(iwe,true);
    assert.equal(iwe[0].releaseId,id);
    const split=context.lib.libraryResults(iwe,'','albums');
    assert.equal(split.length,2);
    assert.equal(split.find(x=>x.release==='album').tracks.length,17);
    assert.equal(split.find(x=>x.release==='single').tracks.length,1);

    // A matching song selects its whole album, even when the other songs
    // do not match; artist search must not match only a song title.
    const queryTracks=[{...collab[0],title:'Needle'},{...collab[0],title:'Other',path:[...collab[0].path.slice(0,-1),'other.flac']}];
    const releases=context.lib.libraryResults(queryTracks,'Needle','albums');
    assert.equal(releases.length,1);assert.equal(releases[0].tracks.length,2);
    assert.equal(context.lib.libraryResults(queryTracks,'Needle','artists').length,0);
    assert.equal(context.lib.libraryResults(queryTracks,'Bob','artists').length,1);
    assert.equal(context.lib.libraryResults(queryTracks,'Bob','artists')[0].tracks.length,2);
    const big=Array.from({length:1500},(_,i)=>({type:'F',encoded:i+'.flac',label:i+'.flac'}));
    const large=await collect(root,async()=>big,async()=>new Map(),()=>true);
    assert.equal(large.tracks.length,1500);assert(!large.partial&&large.done);
    let singles=0,batches=0;
    const batched=await collect(root,async()=>big,async()=>{singles++;return new Map()},()=>true,{
        readBatch:async paths=>{batches++;assert(paths.length<=8);return paths.map(()=>new Map())}
    });
    assert.equal(batched.tracks.length,large.tracks.length);assert.equal(batches,188);assert.equal(singles,0);
    const limited=await collect(root,async()=>big,async()=>new Map(),()=>true,{tracks:5,readBatch:async paths=>{assert.equal(paths.length,5);return paths.map((_,i)=>i===2?null:new Map())}});
    assert.equal(limited.tracks.length,5);assert.equal(limited.unreadable,1);assert.equal(limited.tracks[2].tagReadable,false);
    const folders=Array.from({length:4100},(_,i)=>({type:'D',encoded:'d'+i,label:'d'+i}));
    const full=await collect(root,async p=>p.length===root.length?folders:big.slice(0,5),async()=>new Map(),()=>true);
    assert.equal(full.tracks.length,20500);assert(!full.partial&&full.done);
    const pages=[];
    const paged=await collect(root,async(p,after)=>{
        pages.push(after);
        if(!after)return {entries:[],next:'first'};
        if(after==='first')return {entries:big.slice(0,40),next:'second'};
        return {entries:big.slice(40,60),next:''};
    },async()=>new Map(),()=>true,{folders:1});
    assert.deepEqual(pages,['','first','second']);assert.equal(paged.tracks.length,60);assert(!paged.partial);
    const capped=await collect(root,async()=>big,async()=>new Map(),()=>true,{tracks:700});
    assert.equal(capped.tracks.length,700);assert(capped.partial);
    let alive=true,calls=0;
    for await(const b of context.lib.scanMusic(root,async()=>big,async()=>{calls++;return new Map()},()=>alive)){assert.equal(b.tracks.length,64);alive=false;}
    assert.equal(calls,64);
    const ordered=context.lib.libraryResults([{...result.tracks[0],title:'Z',track:'1/2',disc:'1'},{...result.tracks[1],title:'A',track:'2/2',disc:'1'}],'','tracks',true);
    assert.equal(ordered[0].label,'Z');
    const cacheCode=script.slice(script.indexOf('let artAbort='),script.indexOf('function stopArtwork('));
    let requests=0;
    const origin='http://127.0.0.1:8080';
    const album='/api/art?path=album.mp3',missing='/api/art?path=missing.mp3';
    class ArtworkXHR {
        open(method,url,async){assert.equal(method,'GET');assert.equal(async,true);this.url=url;}
        send(){
            requests++;
            this.responseURL=this.url;
            this.status=this.url.includes('missing')?404:200;
            this.response={size:1024,type:'image/png'};
            queueMicrotask(()=>{if(!this.aborted)this.onload()});
        }
        abort(){this.aborted=true;this.onabort()}
    }
    const cacheContext=vm.createContext({URL,location:{origin},XMLHttpRequest:ArtworkXHR});
    vm.runInContext(cacheCode+';globalThis.cache={cachedArtwork,artForget,clearArtworkCache,requestArtwork};',cacheContext);
    const cache=cacheContext.cache;
    await cache.cachedArtwork(album);await cache.cachedArtwork(album);
    await cache.cachedArtwork(missing);await cache.cachedArtwork(missing);
    assert.equal(requests,2);
    cache.artForget(album);await cache.cachedArtwork(album);assert.equal(requests,3);
    cache.clearArtworkCache();await cache.cachedArtwork(album);assert.equal(requests,4);
    const controller=new AbortController();
    const interrupted=cache.requestArtwork(album,controller.signal);controller.abort();
    await assert.rejects(interrupted,/Artwork cancelled/);
    await assert.rejects(cache.requestArtwork('https://example.com/api/art?path=album.mp3'),/Invalid artwork route/);
    assert.equal(requests,5);
    console.log('PASS: embedded browser syntax, album scope/recursion, incomplete/oversized refusal, mixed tags, album field protection');
})().catch(e=>{console.error(e);process.exitCode=1});

