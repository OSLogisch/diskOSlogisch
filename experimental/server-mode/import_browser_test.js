/* SPDX-License-Identifier: GPL-3.0-or-later */
'use strict';
const assert=require('node:assert/strict'),fs=require('node:fs'),vm=require('node:vm'),zlib=require('node:zlib');
const c=fs.readFileSync('server.c','utf8'),raw=c.slice(c.indexOf('static const char page[]'),c.indexOf('static int equal_token'));
const html=raw.split('\n').filter(s=>s.startsWith('"')).map(s=>JSON.parse(s.replace(/;$/,''))).join('');
const script=html.split('<script>')[1].split('</script>')[0];new vm.Script(script);
const context=vm.createContext({TextEncoder,TextDecoder,DataView,Uint8Array,Blob,DecompressionStream});
vm.runInContext(script.split('/* IMPORT_HELPERS_BEGIN */')[1].split('/* IMPORT_HELPERS_END */')[0]+';globalThis.api={importPlan,folderEntriesForImport,zipEntries,zipExtract,zipCRC};',context);
const {importPlan,folderEntriesForImport,zipEntries,zipExtract,zipCRC}=context.api;
const crc=b=>(zipCRC(0xffffffff,b)^0xffffffff)>>>0;
function archive(entries){
    const locals=[],centrals=[];let offset=0;
    for(const e of entries){
        const name=Buffer.from(e.path),body=Buffer.from(e.data||''),method=e.method||0,packed=method===8?zlib.deflateRawSync(body):body;
        const checksum=e.badCRC?0:crc(body),l=Buffer.alloc(30),d=Buffer.alloc(46);
        l.writeUInt32LE(0x04034b50);l.writeUInt16LE(20,4);l.writeUInt16LE(method,8);l.writeUInt32LE(checksum,14);l.writeUInt32LE(packed.length,18);l.writeUInt32LE(body.length,22);l.writeUInt16LE(name.length,26);
        d.writeUInt32LE(0x02014b50);d.writeUInt16LE(0x314,4);d.writeUInt16LE(20,6);d.writeUInt16LE(method,10);d.writeUInt32LE(checksum,16);d.writeUInt32LE(packed.length,20);d.writeUInt32LE(body.length,24);d.writeUInt16LE(name.length,28);d.writeUInt32LE(e.attr||0,38);d.writeUInt32LE(offset,42);
        locals.push(l,name,packed);centrals.push(d,name);offset+=l.length+name.length+packed.length;
    }
    const central=Buffer.concat(centrals),end=Buffer.alloc(22);end.writeUInt32LE(0x06054b50);end.writeUInt16LE(entries.length,8);end.writeUInt16LE(entries.length,10);end.writeUInt32LE(central.length,12);end.writeUInt32LE(offset,16);
    return new Blob([...locals,central,end]);
}
(async()=>{
    const files=folderEntriesForImport([{webkitRelativePath:'Album/Disc 1/01.flac',size:10},{webkitRelativePath:'Album/Disc 2/02.mp3',size:20}]);
    const plan=importPlan(files,['Music'],encodeURIComponent);
    assert.equal(plan.dirs.join('|'),'Music/Album|Music/Album/Disc%201|Music/Album/Disc%202');assert.equal(plan.files.length,2);
    for(const path of ['../bad','/absolute','a/../b','a\\b','a/.secret','a//b'])assert.throws(()=>importPlan([{path,size:1}],[],encodeURIComponent),/Unsafe/);
    assert.throws(()=>importPlan([{path:'a',size:1},{path:'a/b',size:1}],[],encodeURIComponent),/collision/);
    assert.throws(()=>importPlan([{path:'a',size:1},{path:'a',size:1}],[],encodeURIComponent),/Duplicate/);
    const z=await zipEntries(archive([{path:'Album/',attr:0x40000000},{path:'Album/01.flac',data:'audio'},{path:'Album/Disc 2/02.mp3',data:'more audio',method:8}]));
    const zp=importPlan(z,[],encodeURIComponent);assert.equal(zp.files.length,2);assert.equal(await (await zipExtract(z[1])).text(),'audio');
    assert.equal(await (await zipExtract(z[2])).text(),'more audio');
    await assert.rejects(()=>zipEntries(archive([{path:'../bad',data:'x'}])),/Unsafe/);
    await assert.rejects(()=>zipEntries(archive([{path:'link',data:'target',attr:0xa0000000}])),/Special/);
    const bad=await zipEntries(archive([{path:'bad.mp3',data:'bad',badCRC:true}]));
    await assert.rejects(()=>zipExtract(bad[0]),/checksum/);
    await assert.rejects(()=>zipExtract(z[1],()=>false),/cancelled/);
    console.log('PASS: album folder import planning, ZIP stored/deflated, CRC, traversal, duplicates, symlinks and cancellation');
})().catch(e=>{console.error(e);process.exitCode=1});
