/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef DISKOS_DOWNLOAD_RESUME_PAGE_H
#define DISKOS_DOWNLOAD_RESUME_PAGE_H
#define DOWNLOAD_RESUME_MARKUP "<dialog id=\"downloadDialog\"><h2>Download file</h2><p id=\"downloadName\" style=\"overflow-wrap:anywhere\"></p><progress id=\"downloadProgress\" max=\"1\" value=\"0\" style=\"width:100%\"></progress><p id=\"downloadStatus\" aria-live=\"polite\"></p><button id=\"downloadResume\" hidden>Resume download</button><a id=\"downloadSave\" class=\"download\" hidden>Save file</a><p><a id=\"downloadDirect\" class=\"download\" download=\"\">Standard download</a></p><small>Standard download uses your browser's download manager. Keep this page open for automatic recovery.</small><p><button id=\"downloadClose\">Cancel</button></p></dialog>"
#define DOWNLOAD_RESUME_SCRIPT \
"/* Resumable same-session downloads. Only complete, validated ranges are\n" \
" * retained; the Disc streams them using its existing bounded file sender. */\n" \
"const DOWNLOAD_CHUNK=4*1024*1024,DOWNLOAD_MEMORY=128*1024*1024,DOWNLOAD_RETRIES=5;\n" \
"let downloadJob=null;\n" \
"function downloadLive(j){return downloadJob===j&&!j.cancelled}\n" \
"function downloadFatal(message){const err=Error(message);err.fatal=true;return err}\n" \
"function downloadSize(value){if(value===null||!/^\\d+$/.test(value))return -1;const n=Number(value);return Number.isSafeInteger(n)&&n>=0?n:-1}\n" \
"function downloadUpdate(j,message){if(!downloadLive(j))return;el('downloadProgress').max=j.size>0?j.size:1;el('downloadProgress').value=j.ready&&j.size===0?1:j.offset;el('downloadStatus').textContent=message;el('downloadResume').hidden=j.running||j.ready||j.terminal;el('downloadSave').hidden=!j.ready;el('downloadClose').textContent=j.ready?'Close':'Cancel'}\n" \
"function downloadHttp(r){if(r.status===401||r.status===403)throw downloadFatal('Session expired. Reconnect to the Disc.');if([408,429,500,502,503,504].includes(r.status))throw Error('Temporary server error ('+r.status+')');throw downloadFatal('Download refused ('+r.status+')')}\n" \
"async function downloadRequest(j,init,consume){const controller=new AbortController();j.controller=controller;let timer;const arm=()=>{clearTimeout(timer);timer=setTimeout(()=>controller.abort(),25000)};try{arm();const r=await fetch(j.url,{...init,cache:'no-store',redirect:'error',signal:controller.signal});arm();return await consume(r,arm)}finally{clearTimeout(timer);controller.abort();if(j.controller===controller)j.controller=null}}\n" \
"async function downloadInspect(j){return downloadRequest(j,{method:'HEAD'},r=>{if(r.status!==200)downloadHttp(r);const size=downloadSize(r.headers.get('Content-Length')),tag=r.headers.get('ETag');if(size<0||!tag||!/^\"[^\"]+\"$/.test(tag)||r.headers.get('Accept-Ranges')!=='bytes')throw downloadFatal('Disc did not provide a valid download identity.');return {size,tag}})}\n" \
"async function downloadRange(j,first,last){return downloadRequest(j,{headers:{Range:'bytes='+first+'-'+last,'If-Range':j.tag}},async(r,arm)=>{\n" \
"    if(r.status===200||r.status===416)throw downloadFatal('The file or Disc session changed. Close and start a new download.');\n" \
"    if(r.status!==206)downloadHttp(r);\n" \
"    const length=last-first+1;\n" \
"    if(r.headers.get('ETag')!==j.tag||r.headers.get('Content-Range')!=='bytes '+first+'-'+last+'/'+j.size||downloadSize(r.headers.get('Content-Length'))!==length)throw downloadFatal('File identity or range mismatch. No file was saved.');\n" \
"    let received=0;const chunks=[];\n" \
"    if(r.body&&r.body.getReader){const reader=r.body.getReader();try{for(;;){const {done,value}=await reader.read();if(done)break;arm();received+=value.byteLength;if(received>length)throw downloadFatal('Unexpected download length.');chunks.push(value)}}finally{reader.releaseLock()}}\n" \
"    else{const data=await r.arrayBuffer();received=data.byteLength;chunks.push(data)}\n" \
"    if(received!==length)throw Error('Connection interrupted during range');\n" \
"    return new Blob(chunks,{type:'application/octet-stream'});\n" \
"})}\n" \
"function downloadAmount(n){return n>=1048576?(n/1048576).toFixed(1)+' MiB':n>=1024?(n/1024).toFixed(1)+' KiB':n+' B'}\n" \
"async function downloadRun(j){\n" \
"    if(!downloadLive(j)||j.running||j.ready||j.terminal)return;\n" \
"    j.running=true;j.failures=0;downloadUpdate(j,j.size===null?'Checking file…':'Resuming at '+downloadAmount(j.offset)+'…');\n" \
"    try{while(downloadLive(j)){\n" \
"        try{\n" \
"            if(j.size===null){const meta=await downloadInspect(j);if(!downloadLive(j))return;j.size=meta.size;j.tag=meta.tag;if(j.size>DOWNLOAD_MEMORY){j.terminal=true;downloadUpdate(j,'Large file ('+downloadAmount(j.size)+'). Use Standard download to avoid exhausting phone memory.');return}}\n" \
"            if(j.offset===j.size){j.blob=new Blob(j.parts,{type:'application/octet-stream'});if(j.blob.size!==j.size)throw downloadFatal('Incomplete file. Nothing saved.');j.parts=[];j.objectURL=URL.createObjectURL(j.blob);const a=el('downloadSave');a.href=j.objectURL;a.download=j.name;j.ready=true;downloadUpdate(j,'Download ready — tap Save file.');return}\n" \
"            const last=Math.min(j.size,j.offset+DOWNLOAD_CHUNK)-1;\n" \
"            const part=await downloadRange(j,j.offset,last);if(!downloadLive(j))return;\n" \
"            j.parts.push(part);j.offset+=part.size;j.failures=0;downloadUpdate(j,downloadAmount(j.offset)+' / '+downloadAmount(j.size)+' · '+Math.floor(j.offset*100/j.size)+'%');\n" \
"        }catch(err){\n" \
"            if(!downloadLive(j))return;\n" \
"            if(err.fatal){j.terminal=true;j.parts=[];j.offset=0;downloadUpdate(j,err.message);return}\n" \
"            if(++j.failures>DOWNLOAD_RETRIES){downloadUpdate(j,'Connection interrupted. Rejoin the Disc Wi-Fi and tap Resume download. '+downloadAmount(j.offset)+' retained.');return}\n" \
"            downloadUpdate(j,'Connection interrupted — retry '+j.failures+'/'+DOWNLOAD_RETRIES+' from '+downloadAmount(j.offset)+'…');\n" \
"            await new Promise(resolve=>setTimeout(resolve,Math.min(8000,500*2**(j.failures-1))));\n" \
"        }\n" \
"    }}finally{j.running=false;if(downloadLive(j)){el('downloadResume').hidden=j.ready||j.terminal;el('downloadSave').hidden=!j.ready}}\n" \
"}\n" \
"function downloadDispose(refresh=true){\n" \
"    const j=downloadJob;if(!j)return;downloadJob=null;j.cancelled=true;if(j.controller)j.controller.abort();\n" \
"    if(j.objectURL){const url=j.objectURL;if(j.saveClicked)setTimeout(()=>URL.revokeObjectURL(url),30000);else URL.revokeObjectURL(url)}\n" \
"    j.parts=[];j.blob=null;el('downloadSave').removeAttribute('href');el('downloadSave').hidden=true;\n" \
"    const dialog=el('downloadDialog');if(dialog.open)dialog.close();mutating=false;controls();\n" \
"    if(refresh&&!el('browser').hidden&&activeTab==='library'){if(libResult?.done){renderLibrary();refreshStorage()}else startLibrary()}\n" \
"}\n" \
"function openDownload(path,name){\n" \
"    if(mutating||busy||tagBusy||el('browser').hidden||downloadJob)return;\n" \
"    const url='/api/download?path='+path.join('/');\n" \
"    const j={url,name,size:null,tag:null,offset:0,parts:[],controller:null,objectURL:null,blob:null,running:false,ready:false,terminal:false,cancelled:false,saveClicked:false};\n" \
"    downloadJob=j;stopLibraryIO();mutating=true;controls();el('downloadName').textContent=name;\n" \
"    const direct=el('downloadDirect');direct.href=url;direct.download=name;\n" \
"    el('downloadSave').removeAttribute('href');el('downloadSave').hidden=true;el('downloadResume').hidden=true;el('downloadProgress').value=0;\n" \
"    el('downloadDialog').showModal();downloadRun(j);\n" \
"}\n" \
"el('downloadResume').onclick=()=>{if(downloadJob)downloadRun(downloadJob)};\n" \
"el('downloadClose').onclick=()=>downloadDispose();\n" \
"el('downloadDialog').onclose=()=>{if(!el('downloadDialog').open)downloadDispose()};\n" \
"el('downloadDialog').addEventListener('cancel',e=>{e.preventDefault();downloadDispose()});\n" \
"el('downloadSave').onclick=()=>{if(downloadJob?.ready)downloadJob.saveClicked=true};\n" \
"el('downloadDirect').onclick=()=>{if(downloadJob){const j=downloadJob;j.cancelled=true;if(j.controller)j.controller.abort();setTimeout(()=>{if(downloadJob===j)downloadDispose()},0)}};\n"
#endif
