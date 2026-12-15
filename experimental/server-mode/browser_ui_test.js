/* SPDX-License-Identifier: GPL-3.0-or-later */
'use strict';
const {chromium}=require('playwright');
const {spawn,execFileSync}=require('node:child_process'),fs=require('node:fs'),os=require('node:os'),path=require('node:path'),assert=require('node:assert/strict'),readline=require('node:readline'),net=require('node:net');
const albums=[['A Moment Apart','ODESZA'],['Fieber','Peter Fox'],['Meteora','Linkin Park'],['Kleinstadt','RIN']];
(async()=>{
    const root=fs.mkdtempSync(path.join(os.tmpdir(),'disc-ui-')),out=process.env.SCREENSHOT_DIR||'screenshots';fs.mkdirSync(out,{recursive:true});
    let server,browser;
    try{
        for(const [album,artist] of albums){
            const folder=path.join(root,artist,album);fs.mkdirSync(folder,{recursive:true});
            for(let n=1;n<=2;n++)execFileSync('ffmpeg',['-v','error','-f','lavfi','-i','sine=frequency=440:duration=0.2','-c:a','libmp3lame','-metadata','album='+album,'-metadata','artist='+artist,'-metadata','album_artist='+artist,'-metadata','title=Track '+n,'-metadata','track='+n,path.join(folder,'0'+n+'.mp3')]);
        }
        const port=await new Promise((resolve,reject)=>{const s=net.createServer();s.on('error',reject);s.listen(0,'127.0.0.1',()=>{const p=s.address().port;s.close(()=>resolve(p))})});
        server=spawn('./server-preview',['127.0.0.1',String(port),root,'--write-test'],{stdio:['ignore','pipe','inherit']});
        const lines=readline.createInterface({input:server.stdout});let code;
        for await(const line of lines){if(line.startsWith('CODE ')){code=line.slice(5);break}}
        assert.match(code,/^[0-9a-f]{32}$/);
        browser=await chromium.launch({headless:true});
        const page=await browser.newPage({viewport:{width:393,height:852},deviceScaleFactor:2,isMobile:true,hasTouch:true,colorScheme:'dark'});
        const errors=[];page.on('pageerror',e=>errors.push(String(e)));
        await page.goto('http://127.0.0.1:'+port+'/');
        await page.locator('#code').fill(code);await page.locator('#open').click();
        await page.locator('#libraryRows .musicRow').nth(3).waitFor({state:'visible'});
        await page.locator('#libraryPause').waitFor({state:'hidden'});
        assert.equal(await page.locator('#trackCount').innerText(),'8');assert.equal(await page.locator('#albumCountStat').innerText(),'4');
        assert.match(await page.locator('#storageValue').innerText(),/\d/);
        assert.equal(await page.locator('#libraryRows .musicRow').count(),4);
        const boxes=await Promise.all(['library','upload','tags','settings'].map(k=>page.locator('#tab-'+k).boundingBox()));assert(boxes.every(b=>b&&Math.abs(b.width-boxes[0].width)<2&&Math.abs(b.y-boxes[0].y)<2));
        await page.getByRole('button',{name:'Refresh library',exact:true}).click();
        await page.locator('#libraryRows .musicRow').nth(3).waitFor({state:'visible'});
        await page.locator('#libraryPause').waitFor({state:'hidden'});
        assert.equal(await page.locator('#trackCount').innerText(),'8');
        assert.equal(await page.locator('#libraryRefresh svg').count(),1);
        await page.screenshot({path:path.join(out,'library-dark.png')});
        await page.locator('#librarySearch').fill('Meteora');assert.equal(await page.locator('#libraryRows .musicRow').count(),1);
        await page.locator('#librarySearch').fill('');
        await page.locator('#libraryRows .musicRow').filter({hasText:'Meteora'}).click();assert.equal(await page.locator('#libraryRows .musicRow').count(),2);
        await page.locator('#libraryRows .rowMenu').first().click();await page.getByRole('button',{name:'Add to playlist',exact:true}).click();
        await page.locator('#libraryRows .rowMenu').nth(1).click();await page.getByRole('button',{name:'Add to playlist',exact:true}).click();
        await page.locator('#tab-tags').click();await page.locator('#playlistOpen').click();assert.match(await page.locator('#playlistNotice').innerText(),/2 tracks/);const png=Buffer.from('iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAIAAACQd1PeAAAADElEQVR4nGMoXzUTAANWAbt0PVBdAAAAAElFTkSuQmCC','base64');
        await page.locator('#playlistCoverPick').setInputFiles({name:'cover.png',mimeType:'image/png',buffer:png});
        await page.locator('#playlistCoverImage').waitFor({state:'visible'});
        await page.locator('#playlistCoverRemove').click();await page.locator('#playlistCoverImage').waitFor({state:'hidden'});
        await page.locator('#playlistCoverPick').setInputFiles({name:'cover.png',mimeType:'image/png',buffer:png});
        await page.locator('#playlistCoverImage').waitFor({state:'visible'});
        await page.locator('#playlistName').fill('Test Cover');await page.screenshot({path:path.join(out,'playlist-cover-dark.png')});
        page.once('dialog',d=>d.accept());await page.locator('#playlistSave').click();
        await page.locator('#playlistStatus').filter({hasText:'Saved Test Cover.m3u8 + cover'}).waitFor({state:'visible'});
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
        const lines=original.trimEnd().split('\n');assert.equal(lines.length,4);
        assert.equal(fs.readFileSync(path.join(root,'Test Cover.m3u8'),'utf8'),[lines[0],lines[1],lines[3],lines[2],''].join('\n'));
        assert.deepEqual(fs.readFileSync(path.join(root,'Test Cover.m3u8.png')),coverBefore);
        await page.locator('#playlistClose').click();
        await page.locator('#tab-upload').click();await page.locator('#writes details summary').click();assert(await page.locator('#zipImport').isVisible());await page.screenshot({path:path.join(out,'upload-dark.png')});
        await page.locator('#tab-settings').click();await page.locator('#themeChoice').selectOption('light');await page.locator('#tab-library').click();await page.locator('#libraryRows .musicRow').nth(3).waitFor({state:'visible'});await page.locator('#libraryPause').waitFor({state:'hidden'});assert.equal(await page.locator('#trackCount').innerText(),'8');await page.screenshot({path:path.join(out,'library-light.png')});
        await page.locator('#tab-settings').click();await page.locator('#lock').click();await page.locator('#login').waitFor({state:'visible'});await page.locator('#browser').waitFor({state:'hidden'});
        assert.deepEqual(errors,[]);
        console.log('PASS: real server dashboard, stats, search, album detail, playlist draft, upload, appearance, lock');
    }finally{if(browser)await browser.close();if(server){server.kill('SIGTERM');await new Promise(r=>server.once('exit',r));}fs.rmSync(root,{recursive:true,force:true});}
})().catch(e=>{console.error(e);process.exitCode=1});
