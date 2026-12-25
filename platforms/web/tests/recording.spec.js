const {waitForMainMenu}=require('./main-menu');
// SPDX-License-Identifier: GPL-3.0-or-later
const {test,expect}=require('./recording-context');
const fs=require('node:fs');
const {gameURL,clickControl:clickPublishedControl,clickMainMenu}=require('./main-menu');
async function clickControl(page,key) {
 if(key.startsWith('recording/') && !await page.evaluate(key=>Boolean(glob2Diagnostics.snapshot().controls[key]),key)) {
  await clickMainMenu(page,'settings');
  await clickPublishedControl(page,'nav.8');
 }
 return clickPublishedControl(page,key);
}
const screen=(page,name)=>name==='MainMenuScreen' ? waitForMainMenu(page) : expect.poll(()=>page.evaluate(()=>glob2Diagnostics.snapshot().screen),{timeout:120000}).toContain(name);
for (const variant of ['serial','threaded']) {
 test(`${variant} recording segments full framebuffer and exports OPFS files`,async({page},info)=>{
  const url=new URL(gameURL(),'http://localhost');url.searchParams.set('threads',variant);
  await page.goto(url.pathname+url.search); await screen(page,'MainMenuScreen');
  // Exercise live post-gain worker capture, not only the recorder's silence fill.
  await clickMainMenu(page,'settings');await clickPublishedControl(page,'nav.1');
  await clickPublishedControl(page,'audio.mute');
  await expect.poll(()=>page.evaluate(()=>Module.glob2Music.status.consumedFrames||0)).toBeGreaterThan(48000);
  await page.evaluate(()=>{
   const capture=Module._glob2_audio_capture;
   window.recordedMusic=false;window.musicCaptureCalls=0;window.recordingChecks=0;
   const active=Module._glob2_audio_recording_active;
   Module._glob2_audio_recording_active=()=>{const result=active();if(result)window.recordingChecks++;return result;};
   Module._glob2_audio_capture=(pointer,count,time)=>{
    window.musicCaptureCalls++;
    for(let i=pointer;i<pointer+count*2;i++) if(HEAPU8[i]) {window.recordedMusic=true;break;}
    capture(pointer,count,time);
   };
  });
  await clickPublishedControl(page,'nav.8');
  const completed=()=>page.evaluate(async()=>{
   const root=await(await navigator.storage.getDirectory()).getDirectoryHandle('glob2-recordings',{create:true});
   const values=[];for await(const [name,handle] of root.entries()) if(name.endsWith('.complete')) {try {if((await handle.getFile()).size) values.push(decodeURIComponent(name).slice(0,-9));}catch(_){}};return values.sort();
  });
  const existing=new Set(await completed());
  const sessionOutputs=async()=>(await completed()).filter(path=>!existing.has(path));
  // Each saved segment downloads by itself, under a readable dated name.
  const downloads=[];page.on('download',download=>downloads.push(download));
  await clickControl(page,'recording/toggle');
  await expect.poll(()=>page.evaluate(()=>glob2Diagnostics.snapshot().controls['recording/toggle']?.label)).toMatch(/Stop recording/i);
  await page.waitForTimeout(1500);
  await page.setViewportSize({width:1001,height:701});await page.waitForTimeout(1500);
  await clickControl(page,'recording/toggle');
  await expect.poll(async()=>(await sessionOutputs()).length,{timeout:30000}).toBe(2);
  await expect.poll(()=>downloads.length,{timeout:30000}).toBe(2);
  const downloaded=downloads.map(download=>download.suggestedFilename()).sort();
  expect(downloaded).toEqual((await sessionOutputs()).sort());
  for(const name of downloaded) expect(name).toMatch(/^glob2-\d{4}-\d\d-\d\d_\d\d-\d\d-\d\d(\.part\d{4})?\.mp4$/);
  const automatic=info.outputPath('automatic.mp4');await downloads[0].saveAs(automatic);
  expect(fs.statSync(automatic).size).toBeGreaterThan(1000);
  const audioEvidence=await page.evaluate(()=>({nonzero:window.recordedMusic,captures:window.musicCaptureCalls,activeChecks:window.recordingChecks,gain:Module.glob2Music.gain,status:Module.glob2Music.status}));
  await info.attach('recorded-music',{body:JSON.stringify(audioEvidence),contentType:'application/json'});
  expect(audioEvidence.nonzero,JSON.stringify(audioEvidence)).toBe(true);
  const paths=await sessionOutputs();
  const metadata=await page.evaluate(async paths=>{
   const root=await(await navigator.storage.getDirectory()).getDirectoryHandle('glob2-recordings');
   return await Promise.all(paths.map(async path=>JSON.parse(await(await(await root.getFileHandle(encodeURIComponent(path+'.json'))).getFile()).text())));
  },paths);
  expect(metadata.map(v=>[v.width,v.height]).sort()).toEqual([[1002,702],[1200,900]].sort());
  for(const value of metadata){expect(value.complete).toBe(true);expect(value.video_codec).toBe('h264');expect(value.audio_codec).toBe('aac');expect(value.fps).toBe(30);expect(value.chapters.length).toBeGreaterThan(0);}
  await clickControl(page,'recording/files'); await screen(page,'RecordingFilesScreen');
  const download=page.waitForEvent('download'); await clickControl(page,'export/'+paths[0]);
  const video=await download; const file=info.outputPath('recording.mp4');await video.saveAs(file);
  expect(fs.statSync(file).size).toBeGreaterThan(1000);await info.attach('video',{path:file,contentType:'video/mp4'});
  await info.attach('metadata',{body:JSON.stringify(metadata,null,2),contentType:'application/json'});
 });
}
for(const variant of ['serial','threaded']) {
test(`${variant} missing WebCodecs uses embedded x264`,async({page})=>{
 await page.route('**/recording-video.js',async route=>{const response=await route.fetch();await route.fulfill({response,body:'self.VideoEncoder=undefined;\n'+await response.text()});});
 const url=new URL(gameURL(),'http://localhost');url.searchParams.set('threads',variant);
 await page.goto(url.pathname+url.search);await screen(page,'MainMenuScreen');
 const existing=await page.evaluate(async()=>{const root=await(await navigator.storage.getDirectory()).getDirectoryHandle('glob2-recordings',{create:true});const names=[];for await(const [name]of root.entries())names.push(name);return names;});
 await clickControl(page,'recording/toggle');
 await expect.poll(()=>page.evaluate(()=>glob2Diagnostics.snapshot().controls['recording/toggle']?.label)).toMatch(/Stop recording/i);
 await page.waitForTimeout(4000);await clickControl(page,'recording/toggle');
 await expect.poll(()=>page.evaluate(()=>glob2Diagnostics.snapshot().controls['recording/toggle']?.label)).toMatch(/Start recording/i);
 await expect.poll(()=>page.evaluate(async existing=>{
  const root=await(await navigator.storage.getDirectory()).getDirectoryHandle('glob2-recordings',{create:true});
  for await(const [name,handle]of root.entries()) if(!existing.includes(name)&&name.endsWith('.complete')&&(await handle.getFile()).size){const path=decodeURIComponent(name).slice(0,-9);return JSON.parse(await(await(await root.getFileHandle(encodeURIComponent(path+'.json'))).getFile()).text()).encoder;}return null;
 },existing),{timeout:30000}).toBe('libx264');
});
test(`${variant} OPFS unavailable reports a recording error`,async({page})=>{
 await page.route('**/recording-storage.js',async route=>{const response=await route.fetch();await route.fulfill({response,body:await response.text()+"\nrecordingStorage.initialize=async()=>{throw new Error('OPFS unavailable fixture');};"});});
 const url=new URL(gameURL(),'http://localhost');url.searchParams.set('threads',variant);
 await page.goto(url.pathname+url.search);await screen(page,'MainMenuScreen');await clickControl(page,'recording/toggle');
 await expect.poll(()=>page.title()).toMatch(/recording failed/i);
 await expect.poll(()=>page.evaluate(()=>glob2Diagnostics.snapshot().controls['recording/toggle']?.label)).toMatch(/Start recording/i);
});
}
for(const variant of ['serial','threaded']) {
 test(`${variant} interrupted recording recovers committed fragments`,async({page},info)=>{
  // WebKit only lets the worker read a capture while its synchronous writer is open.
  // Use the real storage flush to signal when reloading can leave a recoverable fragment.
  await page.addInitScript(() => {
   const checkpoints = new BroadcastChannel('recording-test-checkpoint');
   checkpoints.onmessage = ({data}) => { window.recordingCheckpoint = data; };
  });
  await page.route('**/recording-storage.js', async route => {
   const response = await route.fetch();
   await route.fulfill({response, body: await response.text() + `
    const captureSuffix = '.recording/capture.mp4';
    const flushCapture = recordingStorage.flush;
    let captureReported = false;
    recordingStorage.flush = function(id) {
      const result = flushCapture.call(this, id);
      if (result || captureReported) return result;
      const file = this.descriptors.get(id)?.file;
      const path = file && decodeURIComponent(file.handle.name);
      if (!path?.endsWith(captureSuffix)) return result;

      const header = new DataView(new ArrayBuffer(8));
      const length = file.sync.getSize();
      let fragment = false;
      for (let offset = 0; offset + header.byteLength <= length;) {
        if (file.sync.read(header, {at: offset}) !== header.byteLength) break;
        const size = header.getUint32(0), type = header.getUint32(4);
        if (size < header.byteLength || offset + size > length) break;
        if (type === 0x6d6f6f66) fragment = true; // moof
        if (fragment && type === 0x6d646174 && size > header.byteLength) { // mdat
          const channel = new BroadcastChannel('recording-test-checkpoint');
          channel.postMessage(path.slice(0, -captureSuffix.length));
          channel.close();
          captureReported = true;
          break;
        }
        offset += size;
      }
      return result;
    };

    // Reproduce the first exclusive open racing the previous WebKit worker.
    const prepareRecovery = recordingStorage.prepareRecovery;
    recordingStorage.prepareRecovery = async function(path) {
      // If the original worker still owns the lock, let recovery wait for it
      // with its own deadline. Otherwise simulate a short-lived owner.
      await new Promise((resolve, reject) => {
        navigator.locks.request('glob2-recording:' + path, {ifAvailable: true}, async lock => {
          resolve();
          if (lock) await new Promise(release => setTimeout(release, 100));
        }).catch(reject);
      });
      const open = FileSystemFileHandle.prototype.createSyncAccessHandle;
      FileSystemFileHandle.prototype.createSyncAccessHandle = async function() {
        FileSystemFileHandle.prototype.createSyncAccessHandle = open;
        throw new DOMException('Previous worker is closing', 'InvalidStateError');
      };
      return prepareRecovery.call(this, path);
    };`});
  });
  const url=new URL(gameURL(),'http://localhost');url.searchParams.set('threads',variant);
  await page.goto(url.pathname+url.search);await screen(page,'MainMenuScreen');
  await clickControl(page,'recording/toggle');
  await expect.poll(()=>page.evaluate(()=>glob2Diagnostics.snapshot().controls['recording/toggle']?.label)).toMatch(/Stop recording/i);
  await expect.poll(()=>page.evaluate(()=>window.recordingCheckpoint ?? ''), {
   timeout:30000, message:'recording should flush a complete MP4 fragment before reloading',
  }).toMatch(/\.mp4$/);
  const path=await page.evaluate(()=>window.recordingCheckpoint);
  await page.reload();await screen(page,'MainMenuScreen');
  await clickControl(page,'recording/files');await screen(page,'RecordingFilesScreen');
  await clickControl(page,'recover/'+path);
  await expect.poll(()=>page.evaluate(async path=>{
   const {error}=Module.glob2RecordingFilesUI.status();
   if (error) return error;
   const root=await(await navigator.storage.getDirectory()).getDirectoryHandle('glob2-recordings');
   try{return(await(await root.getFileHandle(encodeURIComponent(path+'.complete'))).getFile()).size;}catch(_){return 0;}
  },path),{timeout:60000,message:'recovery should publish the completion marker'}).toBe(1);
  const download=page.waitForEvent('download');await clickControl(page,'export/'+path);
  const video=await download,file=info.outputPath('recovered.mp4');await video.saveAs(file);
  expect(fs.statSync(file).size).toBeGreaterThan(1000);await info.attach('recovered video',{path:file,contentType:'video/mp4'});
 });
 test(`${variant} OPFS full reports an error and retains recovery files`,async({page})=>{
  await page.route('**/recording-storage.js',async route=>{
   const response=await route.fetch();await route.fulfill({response,body:await response.text()+
    "\nconst fixtureWrite=recordingStorage.write.bind(recordingStorage);let fixtureWritten=0;recordingStorage.write=(id,bytes)=>{fixtureWritten+=bytes.length;return fixtureWritten>8192 ? -5 : fixtureWrite(id,bytes);};"});
  });
  const url=new URL(gameURL(),'http://localhost');url.searchParams.set('threads',variant);
  await page.goto(url.pathname+url.search);await screen(page,'MainMenuScreen');await clickControl(page,'recording/toggle');
  await expect.poll(()=>page.title(),{timeout:60000}).toMatch(/recording failed/i);
  await expect.poll(()=>page.evaluate(()=>glob2Diagnostics.snapshot().controls['recording/toggle']?.label)).toMatch(/Start recording/i);
  const retained=await page.evaluate(async()=>{
   const root=await(await navigator.storage.getDirectory()).getDirectoryHandle('glob2-recordings');const names=[];
   for await(const [name,handle]of root.entries())if(decodeURIComponent(name).endsWith('.recording/manifest.json')&&(await handle.getFile()).size)names.push(name);return names;
  });expect(retained.length).toBeGreaterThan(0);
 });
}
