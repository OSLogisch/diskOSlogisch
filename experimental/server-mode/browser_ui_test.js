/* SPDX-License-Identifier: GPL-3.0-or-later */
'use strict';
const {chromium,webkit}=require('playwright');
const engine=process.env.BROWSER_ENGINE==='webkit'?webkit:chromium;
async function folderAction(page,label){await page.locator('#fileOptions:enabled').click();await page.locator('#rowActions').getByRole('button',{name:label,exact:true}).click()}
async function itemAction(page,name,action){await page.getByRole('button',{name:'Actions for '+name,exact:true}).click();await page.locator('#rowActions').getByRole('button',{name:action,exact:true}).click()}
async function noOverflow(page){const size=await page.evaluate(()=>({width:document.documentElement.clientWidth,scroll:document.documentElement.scrollWidth}));assert(size.scroll<=size.width+1,JSON.stringify(size));}
const {spawn,execFileSync}=require('node:child_process'),fs=require('node:fs'),os=require('node:os'),path=require('node:path'),assert=require('node:assert/strict'),readline=require('node:readline'),net=require('node:net');
async function dragFirstDown(page,selector){
    const rows=page.locator(selector),first=rows.nth(0),second=rows.nth(1);
    // Both endpoints must be visible in the same scroll viewport. A bounding
    // box can exist outside a clipped mobile dialog.
    await second.evaluate(el=>el.scrollIntoView({block:'center',inline:'nearest'}));
    const grip=first.getByRole('button',{name:'Drag track 1',exact:true});
    const points=await grip.evaluate((el,sel)=>{
        const row=document.querySelectorAll(sel)[1],a=el.getBoundingClientRect(),b=row.getBoundingClientRect();
        const from={x:a.x+a.width/2,y:a.y+a.height/2},to={x:b.x+b.width/2,y:b.y+b.height/2};
        return {from,to,source:el.contains(document.elementFromPoint(from.x,from.y)),target:row.contains(document.elementFromPoint(to.x,to.y))};
    },selector);
    assert(points.source&&points.target,JSON.stringify(points));
    const before=await rows.locator('span').allTextContents();
    await page.mouse.move(points.from.x,points.from.y);await page.mouse.down();
    await page.mouse.move(points.to.x,points.to.y,{steps:8});await page.mouse.up();
    const after=await rows.locator('span').allTextContents();
    assert.equal(after[0].replace(/^\d+\. /,''),before[1].replace(/^\d+\. /,''));
    assert.equal(after[1].replace(/^\d+\. /,''),before[0].replace(/^\d+\. /,''));
}
const albums=[['A Moment Apart','ODESZA'],['Fieber','Peter Fox'],['Meteora','Linkin Park'],['Kleinstadt','RIN']];
(async()=>{
    const root=fs.mkdtempSync(path.join(os.tmpdir(),'disc-ui-')),out=process.env.SCREENSHOT_DIR||'screenshots';fs.mkdirSync(out,{recursive:true});
    const profile=fs.mkdtempSync(path.join(os.tmpdir(),'disc-browser-profile-'));
    let server,browser,persistent;
    try{
        for(const [album,artist] of albums){
            const folder=path.join(root,artist,album);fs.mkdirSync(folder,{recursive:true});
            for(let n=1;n<=2;n++)execFileSync('ffmpeg',['-v','error','-f','lavfi','-i','sine=frequency=440:duration=0.2','-c:a','libmp3lame','-metadata','album='+album,'-metadata','artist='+artist,'-metadata','album_artist='+artist,'-metadata','title=Track '+n,'-metadata','track='+n,path.join(folder,'0'+n+'.mp3')]);
        }
        const downloadFixture=Buffer.alloc(4*1024*1024+133);for(let i=0;i<downloadFixture.length;i++)downloadFixture[i]=(i*17+Math.floor(i/257))&255;
        fs.writeFileSync(path.join(root,'resume-test.bin'),downloadFixture);
        const many=path.join(root,'Many files');fs.mkdirSync(many);
        for(let i=0;i<75;i++)fs.writeFileSync(path.join(many,'notes-'+i+'.txt'),'');
        const port=await new Promise((resolve,reject)=>{const s=net.createServer();s.on('error',reject);s.listen(0,'127.0.0.1',()=>{const p=s.address().port;s.close(()=>resolve(p))})});
        server=spawn('./server-preview',['127.0.0.1',String(port),root,'--write-test'],{stdio:['ignore','pipe','inherit']});
        const lines=readline.createInterface({input:server.stdout});let code;
        for await(const line of lines){if(line.startsWith('CODE ')){code=line.slice(5);break}}
        assert.match(code,/^[0123456789ABCDEFGHJKMNPQRSTVWXYZ]{6}$/);
        const launchOptions={headless:true,executablePath:process.env.BROWSER_EXECUTABLE||undefined};
        const mobileOptions={viewport:{width:393,height:852},deviceScaleFactor:2,isMobile:true,hasTouch:true,colorScheme:'dark'};
        browser=await engine.launch(launchOptions);
        const page=await browser.newPage(mobileOptions);
        const errors=[];page.on('pageerror',e=>errors.push(String(e)));
        let summaryBatches=0;page.on('request',r=>{if(r.url().includes('/api/summaries?'))summaryBatches++});
        await page.goto('http://127.0.0.1:'+port+'/');
        await page.screenshot({path:path.join(out,'login-dark.png')});
        await page.locator('#code').fill(code);await page.locator('#open').click();
        await page.locator('#libraryRows .musicRow').nth(3).waitFor({state:'visible'});
        await page.locator('#libraryPause').waitFor({state:'hidden'});
        assert.equal(await page.locator('#trackCount').innerText(),'8');assert.equal(await page.locator('#albumCountStat').innerText(),'4');assert.equal(summaryBatches,4);
        assert.match(await page.locator('#storageValue').innerText(),/\d/);
        assert.equal(await page.locator('#libraryRows .musicRow').count(),4);
        const boxes=await Promise.all(['library','upload','tags','settings'].map(k=>page.locator('#tab-'+k).boundingBox()));assert(boxes.every(b=>b&&Math.abs(b.width-boxes[0].width)<2&&Math.abs(b.y-boxes[0].y)<2));
        // Wait for actual artwork completion before tearing down the document.
        // Row visibility alone races IntersectionObserver and the serial image queue.
        await page.locator('#libraryRows .musicRow').last().scrollIntoViewIfNeeded();
        await page.waitForFunction(()=>{const covers=document.querySelectorAll('#libraryRows img[data-art-route]');return covers.length===4&&Array.from(covers).every(img=>artCache.has(img.dataset.artRoute))});
        assert.deepEqual(errors,[]);
        await page.reload();await page.locator('#code').fill(code);await page.locator('#open').click();await page.locator('#libraryRows .musicRow').nth(3).waitFor({state:'visible'});await page.locator('#libraryPause').waitFor({state:'hidden'});assert.equal(summaryBatches,4,'same session should use cached summaries');
        // Force an interrupted same-origin artwork request. A missing image must
        // leave the placeholder and the remaining library usable without a page error.
        const interruptedArt=await page.evaluate(async()=>{
            const controller=new AbortController();
            const pending=requestArtwork('/api/art?path=RIN/Kleinstadt/02.mp3',controller.signal);
            controller.abort();
            try{await pending;return 'unexpected success'}catch(e){return e.message}
        });
        assert.equal(interruptedArt,'Artwork cancelled');
        assert.deepEqual(errors,[]);
        await page.getByRole('button',{name:'Refresh library',exact:true}).click();
        await page.locator('#libraryRows .musicRow').nth(3).waitFor({state:'visible'});
        await page.locator('#libraryPause').waitFor({state:'hidden'});
        assert.equal(await page.locator('#trackCount').innerText(),'8');assert.equal(summaryBatches,8,'manual refresh must read summaries again');
        assert.equal(await page.locator('#libraryRefresh svg').count(),1);
        // Review layout and icon semantics at small-phone, standard-phone, tablet,
        // desktop and landscape widths without reloading the library.
        const navIcons=await page.locator('#bottomNav button svg').evaluateAll(icons=>icons.map(i=>({color:getComputedStyle(i).color,cap:i.getAttribute('stroke-linecap'),join:i.getAttribute('stroke-linejoin'),hidden:i.getAttribute('aria-hidden')})));
        assert.equal(navIcons.length,4);assert.equal(new Set(navIcons.map(i=>i.color)).size,4);
        assert(navIcons.every(i=>i.cap==='round'&&i.join==='round'&&i.hidden==='true'));
        assert.equal(await page.locator('#libraryRows .musicCover .icon-albums').count(),4);
        for(const [width,height] of [[320,640],[393,852],[768,1024],[1280,800],[852,393]]){
            await page.setViewportSize({width,height});await noOverflow(page);
            const bounds=await page.locator('#bottomNav').boundingBox();
            assert(bounds&&bounds.x>=-1&&bounds.x+bounds.width<=width+1);
            const targets=await page.locator('#bottomNav button').evaluateAll(bs=>bs.map(b=>b.getBoundingClientRect().height));
            assert(targets.every(h=>h>=44));
            await page.locator('#libraryRows .rowMenu').first().click();
            const dialog=await page.locator('#rowActions').evaluate(d=>({x:d.getBoundingClientRect().x,right:d.getBoundingClientRect().right,scroll:d.scrollWidth,client:d.clientWidth}));
            assert(dialog.x>=0&&dialog.right<=width+1&&dialog.scroll<=dialog.client+1,JSON.stringify(dialog));
            await page.locator('#rowActionClose').click();
            await page.screenshot({path:path.join(out,'library-'+width+'x'+height+'.png')});
        }
        await page.setViewportSize(mobileOptions.viewport);
        await noOverflow(page);await page.screenshot({path:path.join(out,'library-dark.png')});
        await page.locator('#librarySearch').fill('Meteora');assert.equal(await page.locator('#libraryRows .musicRow').count(),1);
        await page.locator('#librarySearch').fill('');
        await page.locator('#libraryRows .musicRow').filter({hasText:'Meteora'}).click();assert.equal(await page.locator('#libraryRows .musicRow').count(),2);
        await page.screenshot({path:path.join(out,'album-detail-dark.png')});
        await page.locator('#libraryRows .rowMenu').first().click();await page.getByRole('button',{name:'Add to playlist',exact:true}).click();
        await page.locator('#libraryRows .rowMenu').nth(1).click();await page.getByRole('button',{name:'Add to playlist',exact:true}).click();
        await page.locator('#tab-tags').click();await folderAction(page,'Playlist files');assert.match(await page.locator('#playlistNotice').innerText(),/2 tracks/);const png=Buffer.from('iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAIAAACQd1PeAAAADElEQVR4nGMoXzUTAANWAbt0PVBdAAAAAElFTkSuQmCC','base64');
        await page.locator('#playlistSearch').fill('Fieber');assert.equal(await page.locator('#playlistPickerRows li').count(),2);await page.locator('#playlistSearch').fill('');
        await dragFirstDown(page,'#playlistRows li');
        await page.locator('#playlistCoverPick').evaluate(e=>e.closest('details').open=true);
        await page.locator('#playlistCoverPick').setInputFiles({name:'cover.png',mimeType:'image/png',buffer:png});
        await page.locator('#playlistCoverImage').waitFor({state:'visible'});
        await page.locator('#playlistCoverRemove').click();await page.locator('#playlistCoverImage').waitFor({state:'hidden'});
        const useCover=page.getByRole('button',{name:'Use cover from track 1',exact:true});
        await useCover.click();
        await page.locator('#playlistStatus').filter({hasText:'This track has no front cover'}).waitFor();
        assert(await page.locator('#playlistCoverImage').isHidden());
        const embeddedArt=/\/api\/art\?path=/;
        await page.route(embeddedArt,route=>route.fulfill({contentType:'image/png',body:png}));
        await useCover.click();
        await page.locator('#playlistCoverImage').waitFor({state:'visible'});
        await page.unroute(embeddedArt);
        await page.locator('#playlistName').fill('Test Cover');const pickBox=await page.locator('#playlistCoverPick').boundingBox(),artBox=await page.locator('.playlistArt').boundingBox();assert(pickBox&&artBox&&pickBox.width>=200&&pickBox.x+pickBox.width<=artBox.x+artBox.width+1);await noOverflow(page);await page.screenshot({path:path.join(out,'playlist-cover-dark.png')});
        page.once('dialog',d=>d.accept());await page.locator('#playlistSave').click();
        await page.locator('#playlistStatus').filter({hasText:'Saved Test Cover.m3u8 + cover'}).waitFor({state:'visible'})
            .catch(async err=>{throw Error(await page.locator('#playlistStatus').innerText(),{cause:err});});
        assert(fs.existsSync(path.join(root,'Test Cover.m3u8.png'))&&fs.existsSync(path.join(root,'Test Cover.m3u8')));
        page.once('dialog',d=>d.accept());await page.locator('#playlistClear').click();
        await page.locator('#playlistExisting').selectOption({label:'Test Cover.m3u8'});
        await page.locator('#playlistLoad').click();
        await page.locator('#playlistStatus').filter({hasText:'Opened Test Cover'}).waitFor({state:'visible'});
        assert(await page.locator('#playlistCoverImage').isVisible());
        const original=fs.readFileSync(path.join(root,'Test Cover.m3u8'),'utf8'),coverBefore=fs.readFileSync(path.join(root,'Test Cover.m3u8.png'));
        await page.getByRole('button',{name:'Move down track 1',exact:true}).click();
        page.once('dialog',d=>d.accept());await page.locator('#playlistUpdate').click();
        await page.locator('#playlistStatus').filter({hasText:'Playlist updated'}).waitFor({state:'visible'});
        const orderedLines=original.trimEnd().split('\n');assert.equal(orderedLines.length,4);
        assert.equal(fs.readFileSync(path.join(root,'Test Cover.m3u8'),'utf8'),[orderedLines[0],orderedLines[1],orderedLines[3],orderedLines[2],''].join('\n'));
        assert.deepEqual(fs.readFileSync(path.join(root,'Test Cover.m3u8.png')),coverBefore);
        const updated=fs.readFileSync(path.join(root,'Test Cover.m3u8'),'utf8');
        await page.locator('#playlistCoverRemove').click();
        page.once('dialog',d=>d.accept());await page.locator('#playlistArtUpdate').click();
        await page.locator('#playlistStatus').filter({hasText:'Cover removed'}).waitFor({state:'visible'});
        assert(!fs.existsSync(path.join(root,'Test Cover.m3u8.png')));
        await page.locator('#playlistCoverPick').setInputFiles({name:'cover.png',mimeType:'image/png',buffer:png});
        await page.locator('#playlistCoverImage').waitFor({state:'visible'});
        page.once('dialog',d=>d.accept());await page.locator('#playlistArtUpdate').click();
        await page.locator('#playlistStatus').filter({hasText:'Cover saved'}).waitFor({state:'visible'});
        assert(fs.existsSync(path.join(root,'Test Cover.m3u8.png')));
        assert.equal(fs.readFileSync(path.join(root,'Test Cover.m3u8'),'utf8'),updated);
        await page.locator('#playlistClose').click();
        // Capture the existing real tag editor, not a mock-up.
        await page.locator('#tab-library').click();
        await page.locator('#libraryGroup').selectOption('artists');await page.locator('#libraryGroup').selectOption('albums');
        await page.locator('#libraryRows .musicRow').filter({hasText:'Meteora'}).click();
        await page.locator('#libraryRows .rowMenu').first().click();
        await page.getByRole('button',{name:'Open folder',exact:true}).click();
        await page.locator('#files .fileLabel').first().waitFor({state:'visible'});
        for(const row of await page.locator('#files li').all()){
            const geometry=await row.evaluate(el=>{const a=el.querySelector('.fileName').getBoundingClientRect(),b=el.querySelector('.fileMenu').getBoundingClientRect();return {nameRight:a.right,menuLeft:b.left,menuWidth:b.width}});
            assert(geometry.nameRight<=geometry.menuLeft+1&&geometry.menuWidth>=44,JSON.stringify(geometry));
        }
        await noOverflow(page);await page.screenshot({path:path.join(out,'file-manager-dark.png')});
        await itemAction(page,await page.locator('#files .fileLabel').first().innerText(),'Edit song');
        await page.locator('#tagClose:enabled').waitFor({state:'visible'});
        assert(await page.locator('#tagSave').isEnabled());
        await page.screenshot({path:path.join(out,'song-tags-dark.png')});
        const release=page.getByRole('textbox',{name:'Release type',exact:true});
        await release.scrollIntoViewIfNeeded();await page.screenshot({path:path.join(out,'release-type-dark.png')});
        const lyrics=page.getByRole('textbox',{name:'Lyrics',exact:true});
        await lyrics.scrollIntoViewIfNeeded();await page.screenshot({path:path.join(out,'embedded-lyrics-dark.png')});
        await page.locator('#lrcSection').waitFor({state:'visible'});
        await page.locator('#lrcText').scrollIntoViewIfNeeded();
        await page.screenshot({path:path.join(out,'song-lyrics-lrc-dark.png')});
        await page.locator('#coverPick').scrollIntoViewIfNeeded();
        await page.screenshot({path:path.join(out,'song-cover-dark.png')});
        await page.locator('#tagClose').click();
        page.once('dialog',d=>d.accept());
        await folderAction(page,'Edit this album');
        await page.locator('#tagClose:enabled').waitFor({state:'visible'});
        assert(await page.locator('#tagSave').isEnabled());
        await page.locator('#albumScope summary').click();
        await page.screenshot({path:path.join(out,'album-tags-dark.png')});
        await page.locator('#tagClose').click();
        await page.locator('#up').click();await page.locator('#up').click();
        const downloadRoute='**/api/download?path=resume-test.bin';
        const ranges=[];let interrupted=false;
        await page.route(downloadRoute,async route=>{
            const r=route.request(),range=r.headers()['range'];
            if(range){ranges.push(range);if(range.startsWith('bytes=4194304-')&&!interrupted){interrupted=true;await route.abort();return}}
            await route.continue();
        });
        const link=page.locator('#files li').filter({hasText:'resume-test.bin'}).getByRole('link',{name:'Download resume-test.bin',exact:true});
        await link.click();await page.locator('#downloadSave').waitFor({state:'visible'});
        assert(interrupted);assert.deepEqual(ranges,['bytes=0-4194303','bytes=4194304-4194436','bytes=4194304-4194436']);
        const saved=await page.evaluate(async()=>{const bytes=await downloadJob.blob.arrayBuffer();const digest=await crypto.subtle.digest('SHA-256',bytes);return {size:bytes.byteLength,hash:Array.from(new Uint8Array(digest),v=>v.toString(16).padStart(2,'0')).join('')}});
        assert.equal(saved.size,downloadFixture.length);assert.equal(saved.hash,require('node:crypto').createHash('sha256').update(downloadFixture).digest('hex'));
        assert.equal(await page.locator('#downloadSave').getAttribute('download'),'resume-test.bin');
        await page.locator('#downloadClose').click();await page.unroute(downloadRoute);
        // Persist a complete range, tear down the JavaScript document,
        // authenticate again and resume WITHOUT fetching that first range.
        // Keep the normal dialog/UI suite in an ordinary browser context.
        // A separate profile exercises actual IndexedDB persistence.
        persistent=await engine.launchPersistentContext(profile,{...launchOptions,...mobileOptions});
        const resumePage=persistent.pages()[0]||await persistent.newPage();
        resumePage.on('pageerror',e=>errors.push(String(e)));
        await resumePage.goto('http://127.0.0.1:'+port+'/');
        await resumePage.locator('#code').fill(code);await resumePage.locator('#open').click();
        await resumePage.locator('#libraryRows .musicRow').first().waitFor({state:'visible'});
        await resumePage.locator('#tab-tags').click();
        const resumeLink=resumePage.locator('#files li').filter({hasText:'resume-test.bin'}).getByRole('link',{name:'Download resume-test.bin',exact:true});
        // Independently test the real storage policy/quota before asserting
        // the checkpoint path. Private/disabled storage must restart safely.
        const storage=await resumePage.evaluate(async()=>{
            let db;
            try{
                db=await new Promise((resolve,reject)=>{const r=indexedDB.open('diskos-storage-probe',1);r.onupgradeneeded=()=>r.result.createObjectStore('probe');r.onsuccess=()=>resolve(r.result);r.onerror=()=>reject(r.error)});
                const bytes=new Uint8Array(4194304);bytes[0]=27;bytes[bytes.length-1]=91;
                await new Promise((resolve,reject)=>{const t=db.transaction('probe','readwrite');t.objectStore('probe').put(bytes.buffer,'range');t.oncomplete=resolve;t.onabort=()=>reject(t.error);t.onerror=()=>reject(t.error)});
                const result=await new Promise((resolve,reject)=>{const r=db.transaction('probe','readonly').objectStore('probe').get('range');r.onsuccess=()=>resolve(new Uint8Array(r.result));r.onerror=()=>reject(r.error)});
                return {ok:result.length===4194304&&result[0]===27&&result[result.length-1]===91};
            }catch(e){return {ok:false,error:String(e)}}finally{if(db)db.close();try{indexedDB.deleteDatabase('diskos-storage-probe')}catch(e){}}
        });
        assert(storage.ok||storage.error,JSON.stringify(storage));
        await resumePage.route(downloadRoute,async route=>{
            if(route.request().headers()['range']?.startsWith('bytes=4194304-'))await route.abort();
            else await route.continue();
        });
        // The second request cannot start before the first checkpoint commits.
        // Avoid waitForFunction's eval-based polling under the production CSP.
        const secondRange=resumePage.waitForRequest(r=>r.url().includes('/api/download?path=resume-test.bin')&&r.headers()['range']==='bytes=4194304-4194436');
        await resumeLink.click();
        await secondRange;
        const checkpoint=await resumePage.evaluate(()=>({id:downloadJob?.id,persist:downloadJob?.persist,offset:downloadJob?.offset,error:downloadJob?.storageError}));
        assert.equal(checkpoint.offset,4194304,JSON.stringify(checkpoint));
        assert.equal(checkpoint.persist,storage.ok,JSON.stringify({checkpoint,storage}));
        if(!storage.ok)console.log('Browser persistence unavailable, testing safe restart:',storage.error);
        const checkpointId=checkpoint.id;
        assert(checkpointId);
        await resumePage.evaluate(()=>artIO);
        await resumePage.reload();
        await resumePage.unroute(downloadRoute);
        await resumePage.locator('#code').fill(code);await resumePage.locator('#open').click();
        await resumePage.locator('#libraryRows .musicRow').first().waitFor({state:'visible'});
        await resumePage.locator('#tab-tags').click();
        const resumed=[];
        await resumePage.route(downloadRoute,async route=>{
            const range=route.request().headers()['range'];if(range)resumed.push(range);
            await route.continue();
        });
        await resumeLink.click();await resumePage.locator('#downloadSave').waitFor({state:'visible'});
        assert.deepEqual(resumed,storage.ok?['bytes=4194304-4194436']:['bytes=0-4194303','bytes=4194304-4194436']);
        assert.equal(await resumePage.evaluate(()=>downloadJob.blob.size),downloadFixture.length);
        const resumedId=await resumePage.evaluate(()=>downloadJob.id);
        assert.notEqual(resumedId,checkpointId);
        // A stale document's cancellation must not erase the new owner.
        if(storage.ok){
        await resumePage.evaluate(id=>downloadForget({id}),checkpointId);
        const retained=await resumePage.evaluate(()=>downloadTxn('readonly',(s,done)=>{const r=s.get('meta');r.onsuccess=()=>done(r.result)}));
        assert.equal(retained?.id,resumedId);
        assert.equal(retained?.offset,downloadFixture.length);
        }
        const resumedHash=await resumePage.evaluate(async()=>Array.from(new Uint8Array(await crypto.subtle.digest('SHA-256',await downloadJob.blob.arrayBuffer())),v=>v.toString(16).padStart(2,'0')).join(''));
        assert.equal(resumedHash,saved.hash);
        await resumePage.locator('#downloadClose').click();await resumePage.unroute(downloadRoute);
        await persistent.close();persistent=null;
        let changed=false;
        await page.route(downloadRoute,async route=>{
            if(route.request().headers()['range']?.startsWith('bytes=4194304-')&&!changed){
                changed=true;await route.fulfill({status:200,headers:{'ETag':'"changed"','Content-Length':'0'},body:''});return;
            }
            await route.continue();
        });
        await link.click();await page.locator('#downloadStatus').filter({hasText:'The file or Disc session changed'}).waitFor({state:'visible'});
        assert(changed&&await page.locator('#downloadSave').isHidden()&&await page.locator('#downloadResume').isHidden());
        await page.locator('#downloadClose').click();await page.unroute(downloadRoute);
        await page.getByRole('button',{name:'Open folder Many files',exact:true}).click();
        await page.locator('#fileNext:enabled').waitFor({state:'visible'});
        assert.equal(await page.locator('#files li').count(),64);
        await page.locator('#fileNext').click();await page.locator('#filePrevious:enabled').waitFor({state:'visible'});
        assert.equal(await page.locator('#files li').count(),11);await noOverflow(page);
        await page.screenshot({path:path.join(out,'files-next-page.png')});
        await page.locator('#filePrevious').click();await page.locator('#fileNext:enabled').waitFor({state:'visible'});
        assert.equal(await page.locator('#files li').count(),64);
        // Select, copy and paste two files using the normal file browser.
        const copyNames=await page.locator('#files .fileLabel').allTextContents();
        await page.locator('#fileSearch').fill(copyNames[0]);assert.equal(await page.locator('#files li').count(),1);await page.locator('#fileSearch').fill('');
        await page.locator('#fileSelect').click();
        for(const name of copyNames.slice(0,2))await page.getByRole('checkbox',{name:'Select '+name,exact:true}).click();
        assert.equal(await page.locator('#fileSelectedCount').innerText(),'2 selected');await page.locator('#fileCopy').click();
        await page.locator('#paste').click();assert.match(await page.locator('#fileStatus').innerText(),/different destination/);
        await page.locator('#path').getByRole('button',{name:'microSD',exact:true}).click();
        await page.locator('#fileOptions:enabled').waitFor({state:'visible'});page.once('dialog',d=>d.accept('File batch destination'));await page.locator('#mkdir').click();
        await page.getByRole('button',{name:'Open folder File batch destination',exact:true}).click();
        await page.locator('#paste:enabled').click();await page.locator('#fileStatus').filter({hasText:'2 of 2 completed'}).waitFor({state:'visible'});
        for(const name of copyNames.slice(0,2)){assert(fs.existsSync(path.join(root,'File batch destination',name)));assert(fs.existsSync(path.join(many,name)))}
        await page.locator('#up').click();await page.getByRole('button',{name:'Open folder Many files',exact:true}).click();await page.locator('#fileNext:enabled').waitFor({state:'visible'});
        const removed=await page.locator('#files li .fileLabel').first().innerText();
        const trashMove=page.waitForResponse(r=>r.request().method()==='POST'&&r.url().includes('/api/trash?path='));
        page.once('dialog',d=>d.accept());await itemAction(page,removed,'Move to Trash');
        const trashMoved=await trashMove;assert.equal(trashMoved.status(),200,await trashMoved.text());
        assert(!fs.existsSync(path.join(many,removed)));
        await folderAction(page,'Trash');await page.locator('#trashRows li').waitFor({state:'visible'});
        assert.match(await page.locator('#trashRows').innerText(),new RegExp(removed));
        await page.getByRole('button',{name:'Restore',exact:true}).click();
        await page.locator('#trashRows li').waitFor({state:'detached'});
        await page.locator('#trashClose').click();
        assert(fs.existsSync(path.join(many,removed)));
        await page.locator('#fileNext:enabled').waitFor({state:'visible'});
        async function moveToTrash(){
            const name=await page.locator('#files li .fileLabel').first().innerText();
            const response=page.waitForResponse(r=>r.request().method()==='POST'&&r.url().includes('/api/trash?path='));
            page.once('dialog',d=>d.accept());
            await itemAction(page,name,'Move to Trash');
            assert.equal((await response).status(),200);
            await page.locator('#fileOptions:enabled').waitFor({state:'visible'});
            return name;
        }
        const permanent=await moveToTrash();
        await folderAction(page,'Trash');
        await page.getByRole('button',{name:'Delete permanently',exact:true}).waitFor({state:'visible'});
        page.once('dialog',d=>d.accept());
        await page.getByRole('button',{name:'Delete permanently',exact:true}).click();
        await page.locator('#trashStatus').filter({hasText:/^Permanently deleted$/}).waitFor({state:'visible'});
        await page.locator('#trashClose:enabled').click();
        assert(!fs.existsSync(path.join(many,permanent)));
        await moveToTrash();await moveToTrash();
        await folderAction(page,'Trash');
        await page.getByRole('button',{name:'Delete permanently',exact:true}).first().waitFor({state:'visible'});
        page.once('dialog',d=>d.accept());await page.locator('#trashEmpty').click();
        await page.locator('#trashRows li').first().waitFor({state:'detached'});
        await page.locator('#trashClose:enabled').click();
        assert.equal(fs.readdirSync(path.join(path.dirname(many),'.diskos-trash')).length,0);
        const orphan=path.join(many,'.diskos-resume-'+'e'.repeat(32));
        fs.mkdirSync(orphan);fs.writeFileSync(path.join(orphan,'data'),'partial');
        await folderAction(page,'Incomplete uploads');
        await page.getByRole('button',{name:'Discard transfer',exact:true}).waitFor({state:'visible'});
        page.once('dialog',d=>d.accept());await page.getByRole('button',{name:'Discard transfer',exact:true}).click();
        await page.locator('#transfersStatus').filter({hasText:/^Transfer discarded$/}).waitFor({state:'visible'});
        await page.locator('#transfersClose:enabled').click();assert(!fs.existsSync(orphan));
        await page.locator('#up').click();
        await page.locator('#tab-library').click();
        await page.locator('#libraryGroup').selectOption('artists');await page.locator('#libraryGroup').selectOption('albums');
        await page.locator('#tab-tags').click();
        await page.locator('#tab-upload').click();await page.locator('#writes details summary').click();assert(await page.locator('#zipImport').isVisible());const folderBox=await page.locator('#folderImport').boundingBox(),zipLabel=await page.locator('label[for=zipPick]').boundingBox();assert(folderBox&&zipLabel&&zipLabel.y>=folderBox.y+folderBox.height+8);await noOverflow(page);await page.screenshot({path:path.join(out,'upload-dark.png')});
        await page.locator('#tab-settings').click();await page.screenshot({path:path.join(out,'settings-dark.png')});await page.locator('#themeChoice').selectOption('light');await page.locator('#tab-library').click();await page.locator('#libraryRows .musicRow').nth(3).waitFor({state:'visible'});await page.locator('#libraryPause').waitFor({state:'hidden'});assert.equal(await page.locator('#trackCount').innerText(),'8');await page.screenshot({path:path.join(out,'library-light.png')});
        const reconnectRoute='**/api/upload-resume?path=reconnect.txt';
        const reconnectBody=Buffer.from('The published file must survive a lost response.');
        let droppedStatus=0,failedChecks=0,verified=0;
        await page.route(reconnectRoute,async route=>{
            const method=route.request().method();
            if(method==='PUT'&&!droppedStatus){
                // WebKit interception can omit the XHR Blob body when replaying a request.
                const response=await route.fetch({postData:reconnectBody});
                droppedStatus=response.status();
                await route.abort();
            }else if(method==='GET'&&failedChecks<2){
                failedChecks++;
                await route.abort();
            }else{
                if(method==='POST')verified++;
                await route.continue();
            }
        });
        await page.locator('#tab-upload').click();
        await page.locator('#pick').setInputFiles({name:'reconnect.txt',mimeType:'text/plain',buffer:reconnectBody});
        page.once('dialog',dialog=>dialog.accept());
        await page.locator('#upload').click();
        await page.locator('#uploadCancel').waitFor({state:'hidden'});
        assert.match(await page.locator('#transfer').innerText(),/1 \/ 1 uploaded/);
        assert.equal(droppedStatus,201);
        assert.equal(failedChecks,2);
        assert.equal(verified,1);
        assert.deepEqual(fs.readFileSync(path.join(root,'reconnect.txt')),reconnectBody);
        await page.unroute(reconnectRoute);
        const partialRoute='**/api/upload-resume?path=partial-retry.txt';
        const chunkSize=4*1024*1024;
        const partialBody=Buffer.alloc(2*chunkSize+11,0x61);
        partialBody.fill(0x62,chunkSize);
        let checkpointStatus=0,unavailable=0;
        const offsets=[],verificationOffsets=[],verificationMatches=[];
        await page.route(partialRoute,async route=>{
            const request=route.request();
            const method=request.method();
            const offset=Number(request.headers()['x-upload-offset']);
            if(method==='PUT'){
                offsets.push(offset);
                if(offset===chunkSize&&!checkpointStatus){
                    const reply=await route.fetch({postData:partialBody.subarray(chunkSize,2*chunkSize)});
                    checkpointStatus=reply.status();
                    await route.fulfill({status:503,body:'Transfer unavailable; retry from checkpoint'});
                    return;
                }
            }else if(method==='GET'){
                if(++unavailable===1){
                    await route.fulfill({status:503,body:'Transfer unavailable; retry from checkpoint'});
                    return;
                }
            }else if(method==='POST'){
                verificationOffsets.push(offset);
                verificationMatches.push(request.headers()['if-match']);
            }
            await route.continue();
        });
        await page.locator('#pick').setInputFiles({name:'partial-retry.txt',mimeType:'text/plain',buffer:partialBody});
        page.once('dialog',dialog=>dialog.accept());
        await page.locator('#upload').click();
        await page.locator('#uploadCancel').waitFor({state:'hidden'});
        assert.match(await page.locator('#transfer').innerText(),/1 \/ 1 uploaded/);
        assert.equal(checkpointStatus,200);
        assert.equal(unavailable,2);
        assert.deepEqual(offsets,[0,chunkSize,2*chunkSize]);
        assert.deepEqual(verificationOffsets,[0,chunkSize]);
        assert.equal(verificationMatches[0],undefined);
        assert.match(verificationMatches[1],/^".+"$/);
        assert.deepEqual(fs.readFileSync(path.join(root,'partial-retry.txt')),partialBody);
        await page.unroute(partialRoute);
        const emptyRoute='**/api/upload-resume?path=reconnect-empty.txt';
        let emptyCreated=0,emptyVerified=0;
        await page.route(emptyRoute,async route=>{
            const method=route.request().method();
            if(method==='PUT'&&!emptyCreated){
                const response=await route.fetch();
                emptyCreated=response.status();
                await route.abort();
                return;
            }
            if(method==='POST')emptyVerified++;
            await route.continue();
        });
        await page.locator('#pick').setInputFiles({name:'reconnect-empty.txt',mimeType:'text/plain',buffer:Buffer.alloc(0)});
        page.once('dialog',dialog=>dialog.accept());
        await page.locator('#upload').click();
        await page.locator('#uploadCancel').waitFor({state:'hidden'});
        assert.match(await page.locator('#transfer').innerText(),/1 \/ 1 uploaded/);
        assert.equal(emptyCreated,201);
        assert.equal(emptyVerified,1);
        assert.equal(fs.statSync(path.join(root,'reconnect-empty.txt')).size,0);
        await page.unroute(emptyRoute);


        await page.locator('#tab-library').click();
        await page.locator('#libraryRefresh:not([aria-busy])').waitFor();
        const moreMusic=path.join(root,'More music');
        fs.mkdirSync(moreMusic);
        for(let n=1;n<=26;n++){
            const folder=path.join(moreMusic,'Album '+String(n).padStart(2,'0'));
            fs.mkdirSync(folder);
            const original=path.join(root,'ODESZA','A Moment Apart','01.mp3');
            execFileSync('ffmpeg',['-v','error','-i',original,'-c:a','copy','-metadata','album=Page test '+n,'-metadata','RELEASETYPE='+(n%2?'album':'ep'),...(n===1?['-metadata','artist=Alice; Bob']:[]),path.join(folder,'song.mp3')]);
        }
        await page.locator('#libraryRefresh').click();
        await page.locator('#libraryRefresh:not([aria-busy])').waitFor();
        assert.equal(await page.locator('#trackCount').innerText(),'34');
        assert.equal(await page.locator('#albumCountStat').innerText(),'30');
        const musicRows=page.locator('#libraryRows .musicRow');
        const continuous=await musicRows.allTextContents();
        assert.equal(continuous.length,30);
        assert.equal(new Set(continuous).size,30);
        assert(await page.locator('#libraryPages').isHidden());
        await page.locator('#releaseFilter').selectOption('album');
        assert.equal(await musicRows.count(),13);
        await page.locator('#releaseFilter').selectOption('ep');
        assert.equal(await musicRows.count(),13);
        await page.locator('#releaseFilter').selectOption('');
        assert.equal(await musicRows.count(),30);
        await page.locator('#libraryGroup').selectOption('artists');
        await page.locator('#librarySearch').fill('Alice');
        assert.equal(await musicRows.count(),1);
        await musicRows.first().click();
        assert.equal(await musicRows.count(),1);
        assert.match(await page.locator('#libraryDetail').innerText(),/Alice/);
        await page.locator('#libraryDetail').getByRole('button',{name:'Back'}).click();
        await page.locator('#libraryGroup').selectOption('albums');
        await page.locator('#librarySearch').fill('Meteora');
        assert.equal(await musicRows.count(),1);
        assert(await page.locator('#libraryPages').isHidden());
        await musicRows.first().click();
        await page.locator('#libraryRows .rowMenu').first().click();
        await page.locator('#rowActions').getByRole('button',{name:'Edit song',exact:true}).click();
        await page.locator('#tagClose:enabled').waitFor({state:'visible'});
        const title=page.locator('#tagFields textarea[aria-label="Title"]');
        await title.fill('Updated library title');
        await page.locator('#tagSave').click();
        await page.locator('#tagStatus').filter({hasText:'1 / 1 saved'}).waitFor();
        await page.locator('#tagClose').click();
        await page.locator('#tab-library').click();
        await page.locator('#libraryRefresh:not([aria-busy])').waitFor();
        await page.locator('#libraryGroup').selectOption('tracks');
        await page.locator('#librarySearch').fill('Updated library title');
        assert.equal(await musicRows.count(),1);
        await page.locator('#tab-settings').click();await page.locator('#lock').click();await page.locator('#login').waitFor({state:'visible'});await page.locator('#browser').waitFor({state:'hidden'});
        assert.deepEqual(errors,[]);
        console.log('PASS: real server dashboard, stats, search, album detail, playlist draft, upload, appearance, lock');
        const oldServer=server;await new Promise(resolve=>{oldServer.once('exit',resolve);oldServer.kill('SIGTERM')});server=null;
        const nativeRoot=path.join(root,'native-ram');fs.mkdirSync(nativeRoot);
        fs.writeFileSync(path.join(nativeRoot,'Native.m3u8'),'#EXTM3U\n#PLAYLIST:Native example\none.mp3\ntwo.flac\nthree.mp3\n');
        fs.writeFileSync(path.join(nativeRoot,'Native2.m3u8'),'#EXTM3U\n#PLAYLIST:Other playlist\none.mp3\n');
        fs.writeFileSync(path.join(nativeRoot,'Native24.m3u8'),'#EXTM3U\n#PLAYLIST:Empty playlist\n');fs.writeFileSync(path.join(nativeRoot,'NativeIndex.txt'),'#PARTIAL\nNative.m3u8\n-Native2.m3u8\n+Native3.m3u8\nNative24.m3u8\n');
        fs.writeFileSync(path.join(nativeRoot,'Native3.m3u8'),'#EXTM3U\n#NEW:New playlist\n');fs.writeFileSync(path.join(nativeRoot,'Native3.m3u8.allow-new'),'');fs.writeFileSync(path.join(nativeRoot,'Native3.m3u8.allow-art'),'');fs.writeFileSync(path.join(nativeRoot,'Native2.m3u8.allow-delete'),'');
        fs.writeFileSync(path.join(nativeRoot,'NativeCatalog.txt'),'#TRUNCATED\none.mp3\ntwo.flac\nthree.mp3\nfour.mp3\n'+Array.from({length:85},(_,i)=>'track-'+i+'.mp3\n').join(''));
        fs.writeFileSync(path.join(nativeRoot,'Native.m3u8.png'),png);fs.writeFileSync(path.join(nativeRoot,'Native2.m3u8.jpg'),Buffer.from('/9j/4AAQSkZJRgABAQAAAQABAAD/2wBDAAgGBgcGBQgHBwcJCQgKDBQNDAsLDBkSEw8UHRofHh0aHBwgJC4nICIsIxwcKDcpLDAxNDQ0Hyc5PTgyPC4zNDL/2wBDAQkJCQwLDBgNDRgyIRwhMjIyMjIyMjIyMjIyMjIyMjIyMjIyMjIyMjIyMjIyMjIyMjIyMjIyMjIyMjIyMjIyMjL/wAARCAACAAIDASIAAhEBAxEB/8QAFQABAQAAAAAAAAAAAAAAAAAAAAf/xAAUEAEAAAAAAAAAAAAAAAAAAAAA/8QAFQEBAQAAAAAAAAAAAAAAAAAABQb/xAAUEQEAAAAAAAAAAAAAAAAAAAAA/9oADAMBAAIRAxEAPwCfgHE6/9k=','base64'));fs.writeFileSync(path.join(nativeRoot,'Native2.m3u8.jpeg-art'),'');fs.writeFileSync(path.join(nativeRoot,'Native2.m3u8.allow-art'),'');fs.writeFileSync(path.join(nativeRoot,'Native24.m3u8.allow-art'),'');
        server=spawn('./server-preview',['127.0.0.1',String(port),nativeRoot,'--native-playlist-test'],{stdio:['ignore','pipe','inherit']});
        const nativeLines=readline.createInterface({input:server.stdout});let nativeCode;
        for await(const line of nativeLines){if(line.startsWith('CODE ')){nativeCode=line.slice(5);break}}
        assert.match(nativeCode,/^[0123456789ABCDEFGHJKMNPQRSTVWXYZ]{6}$/);
        await browser.close();browser=await engine.launch({headless:true,executablePath:process.env.BROWSER_EXECUTABLE||undefined});
        const nativePage=await browser.newPage({viewport:{width:393,height:852},deviceScaleFactor:2,isMobile:true,hasTouch:true,colorScheme:'dark'});
        nativePage.on('pageerror',err=>errors.push(String(err)));
        await nativePage.goto('http://127.0.0.1:'+port+'/');
        await nativePage.locator('#code').fill(nativeCode);await nativePage.locator('#open').click();
        await nativePage.locator('#editor').waitFor({state:'visible'});assert(await nativePage.locator('#indexNotice').isVisible());
        assert.equal(await nativePage.locator('#name').inputValue(),'Native example');await nativePage.locator('#nativeCover').waitFor({state:'visible'});assert(await nativePage.locator('#artPick').isHidden());
        await dragFirstDown(nativePage,'#rows li');
        await nativePage.getByRole('button',{name:'Remove track 3',exact:true}).click();
        await nativePage.locator('#name').fill('Renamed playlist');
        await nativePage.locator('#addSongs summary').click();assert.match(await nativePage.locator('#catalogCount').innerText(),/partial catalog/);await nativePage.locator('#catalogNext').click();assert.match(await nativePage.locator('#catalogCount').innerText(),/page 2 of/);await nativePage.locator('#catalogPrev').click();await nativePage.locator('#search').fill('four');
        await nativePage.getByRole('button',{name:'Add four.mp3',exact:true}).click();
        await nativePage.locator('#save').click();
        await nativePage.locator('#status').filter({hasText:'Saved. Apply changes'}).waitFor({state:'visible'});
        assert.equal(fs.readFileSync(path.join(nativeRoot,'Native.m3u8'),'utf8'),'#EXTM3U\n#PLAYLIST:Renamed playlist\ntwo.flac\none.mp3\nfour.mp3\n');
        await noOverflow(nativePage);await nativePage.screenshot({path:path.join(out,'native-playlist-dark.png')});
        await nativePage.setViewportSize({width:320,height:700});await noOverflow(nativePage);await nativePage.screenshot({path:path.join(out,'native-playlist-small.png')});await nativePage.setViewportSize({width:393,height:852});
        await nativePage.locator('#name').fill('Unsaved change');assert(await nativePage.locator('#dirty').isVisible());nativePage.once('dialog',d=>d.dismiss());await nativePage.locator('#lock').click();assert(await nativePage.locator('#editor').isVisible());nativePage.once('dialog',d=>d.dismiss());await nativePage.locator('#selection').selectOption('Native2.m3u8');assert.equal(await nativePage.locator('#selection').inputValue(),'Native.m3u8');await nativePage.locator('#name').fill('Renamed playlist');assert(await nativePage.locator('#dirty').isHidden());
        await nativePage.locator('#selection').selectOption('Native2.m3u8');assert.equal(await nativePage.locator('#name').inputValue(),'Other playlist');await nativePage.locator('#selection').waitFor({state:'visible'});await nativePage.locator('#selection:enabled').waitFor({state:'visible'});
        await nativePage.locator('#selection').selectOption('Native.m3u8');assert.equal(await nativePage.locator('#name').inputValue(),'Renamed playlist');await nativePage.locator('#selection:enabled').waitFor({state:'visible'});
        await nativePage.locator('#selection').selectOption('Native2.m3u8');await nativePage.locator('#artRemove').waitFor({state:'visible'});await nativePage.locator('#artPick:enabled').waitFor({state:'visible'});await nativePage.locator('#artPick').setInputFiles({name:'cover.png',mimeType:'image/png',buffer:png});await nativePage.locator('#artStatus').filter({hasText:'Cover saved to RAM'}).waitFor({state:'visible'});assert.equal(fs.readFileSync(path.join(nativeRoot,'Native2.m3u8.jpg')).readUInt16BE(0),0xffd8);nativePage.once('dialog',d=>d.accept());await nativePage.locator('#artRemove').click();await nativePage.locator('#nativeCover').waitFor({state:'hidden'});assert(!fs.existsSync(path.join(nativeRoot,'Native2.m3u8.jpg')));await nativePage.locator('#selection:enabled').waitFor({state:'visible'});
        await nativePage.locator('#selection').selectOption('Native24.m3u8');assert.equal(await nativePage.locator('#rows li').count(),0);assert.equal(await nativePage.locator('#name').inputValue(),'Empty playlist');
        await nativePage.locator('#artPick').waitFor({state:'visible'});await nativePage.locator('#artPick').setInputFiles({name:'cover.png',mimeType:'image/png',buffer:png});await nativePage.locator('#nativeCover').waitFor({state:'visible'});assert(fs.existsSync(path.join(nativeRoot,'Native24.m3u8.png')));
        await nativePage.locator('#artStatus').filter({hasText:'Cover saved to RAM'}).waitFor({state:'visible'});assert.deepEqual(errors,[]);
        await nativePage.locator('#selection:enabled').waitFor({state:'visible'});await nativePage.locator('#newNative').click();assert.equal(await nativePage.locator('#selection').inputValue(),'Native3.m3u8');await nativePage.locator('#selection:enabled').waitFor({state:'visible'});await nativePage.locator('#name').fill('Created on phone');nativePage.once('dialog',d=>d.accept());await nativePage.locator('#save').click();await nativePage.locator('#status').filter({hasText:'Saved. Apply changes'}).waitFor({state:'visible'});assert.match(fs.readFileSync(path.join(nativeRoot,'Native3.m3u8'),'utf8'),/#PLAYLIST:Created on phone/);await nativePage.locator('#artPick:enabled').waitFor({state:'visible'});await nativePage.locator('#artPick').setInputFiles({name:'cover.png',mimeType:'image/png',buffer:png});await nativePage.locator('#nativeCover').waitFor({state:'visible'});assert(fs.existsSync(path.join(nativeRoot,'Native3.m3u8.png')));await nativePage.screenshot({path:path.join(out,'native-playlist-create-dark.png')});await nativePage.locator('#deleteNative').filter({hasText:'Cancel creation'}).waitFor({state:'visible'});nativePage.once('dialog',d=>d.accept());await nativePage.locator('#deleteNative').click();await nativePage.getByRole('button',{name:'Create playlist'}).waitFor({state:'visible'});assert.match(fs.readFileSync(path.join(nativeRoot,'Native3.m3u8'),'utf8'),/#NEW:/);assert(!fs.existsSync(path.join(nativeRoot,'Native3.m3u8.png')));
        await nativePage.locator('#selection:enabled').waitFor({state:'visible'});await nativePage.locator('#selection').selectOption('Native2.m3u8');await nativePage.locator('#deleteNative').waitFor({state:'visible'});nativePage.once('dialog',d=>d.accept());await nativePage.locator('#deleteNative').click();await nativePage.getByRole('button',{name:'Undo deletion'}).waitFor({state:'visible'});assert.match(fs.readFileSync(path.join(nativeRoot,'Native2.m3u8'),'utf8'),/#DELETE:/);await nativePage.screenshot({path:path.join(out,'native-playlist-delete-dark.png')});await nativePage.locator('#deleteNative').click();await nativePage.getByRole('button',{name:'Delete playlist'}).waitFor({state:'visible'});assert.match(fs.readFileSync(path.join(nativeRoot,'Native2.m3u8'),'utf8'),/#PLAYLIST:/);await nativePage.locator('#selection:enabled').waitFor({state:'visible'});fs.writeFileSync(path.join(nativeRoot,'Native24.m3u8.png'),'invalid cover');await nativePage.locator('#selection').selectOption('Native24.m3u8');await nativePage.locator('#artStatus').filter({hasText:'playlist editing still enabled'}).waitFor({state:'visible'});assert(await nativePage.locator('#artPick').isHidden());await nativePage.locator('#save:enabled').waitFor({state:'visible'});await nativePage.locator('#name').fill('Cover failure does not block edits');nativePage.once('dialog',d=>d.accept());await nativePage.locator('#save').click();await nativePage.locator('#status').filter({hasText:'Saved. Apply changes'}).waitFor({state:'visible'});assert.deepEqual(errors,[]);
        console.log('PASS: dedicated native playlist browser, order/remove/save RAM draft and artwork');
    }finally{if(persistent)await persistent.close();if(browser)await browser.close();if(server){server.kill('SIGTERM');await new Promise(r=>server.once('exit',r));}fs.rmSync(root,{recursive:true,force:true});fs.rmSync(profile,{recursive:true,force:true});}
})().catch(e=>{console.error(e);process.exitCode=1});

