const {waitForMainMenu}=require('./main-menu');
const {test,expect}=require('@playwright/test');
const {clickMainMenu,clickSettingsDone,gameURL,clickControl,clickListRow}=require('./main-menu');
const fs=require('node:fs/promises');
const state=page=>page.evaluate(()=>glob2Diagnostics.snapshot());
const screen=async(page,name)=>{
  if(name==='MainMenuScreen') {
    await expect.poll(async()=>{
      const s=await state(page);
      if(/MainMenuScreen|IntroductionOfferScreen/.test(s.screen+' '+s.screenClass)) return true;
      if(s.screen.includes('CampaignMainMenu') && s.controls.back?.enabled) {
        await clickControl(page,'back');
        // A consumed Back starts the transition. Do not send it again while
        // the old screen name remains published with its controls removed.
        return true;
      }
      return false;
    }, {timeout:60000}).toBe(true);
    return waitForMainMenu(page);
  }
  return expect.poll(async()=>(await state(page)).screen).toContain(name);
};
const stored=page=>page.evaluate(()=>glob2Diagnostics.campaignDigest('Browser_Test_Campaign.txt'));
const fixture=require('node:fs').readFileSync(require('node:path').resolve(__dirname,'../../../test/fixtures/campaign/Browser_Test_Campaign.txt'),'utf8');
async function campaign(page) {
  // A fixture definition is file input only; all progress and UI changes use real controls.
  await page.evaluate(text=>FS.writeFile('/campaigns/Browser_Test_Campaign.txt',text),fixture);
  // The main menu offers Campaign when it opens with one installed.
  await clickMainMenu(page,'settings');await screen(page,'SettingsScreen');
  await clickSettingsDone(page);await screen(page,'MainMenuScreen');
  await clickMainMenu(page,'campaign');await screen(page,'CampaignMainMenu');
  await clickControl(page,(await stored(page)) ? 'load' : 'new');await screen(page,'CampaignSelectorScreen');
  await clickListRow(page,'campaigns',0);await clickControl(page,'ok');
  await screen(page,'CampaignMenuScreen');
}
async function backup(page) {
  const downloading=page.waitForEvent('download');await clickControl(page,'export');
  const download=await downloading;expect(download.suggestedFilename()).toBe('campaign-progress.campaign');
  return fs.readFile(await download.path());
}
async function restore(page,buffer) {
  const selecting=page.waitForEvent('filechooser');await clickControl(page,'import');
  await (await selecting).setFiles({name:'backup.campaign',mimeType:'application/octet-stream',buffer});
}
// Produce a prior-progress fixture from an actual exported campaign definition.
// Tests deliver it through the user's file chooser, never by editing game state.
function completedFirst(original) {
  const bytes=Buffer.from(original);let offset=8;
  const text=()=>{const length=bytes.readUInt32BE(offset);offset+=4+length;};
  expect(bytes.subarray(0,4).toString()).toBe('G2CP');
  text();text();const count=bytes.readUInt32BE(offset);offset+=4;expect(count).toBeGreaterThan(0);
  text();text();const prerequisites=bytes.readUInt32BE(offset);offset+=4;
  for(let i=0;i<prerequisites;i++)text();
  bytes[offset]=1;bytes[offset+1]=1;
  return bytes;
}

test.beforeEach(async({page})=>{test.setTimeout(180000);await page.goto(gameURL());await screen(page,'MainMenuScreen');});

test('campaign progress merges through the chooser, survives reload and rejects invalid backups',async({page},info)=>{
  await campaign(page);
  const initial=await backup(page), completed=completedFirst(initial);
  await restore(page,completed);await expect.poll(async()=>(await state(page)).import).toBe('succeeded');
  expect(await backup(page)).toEqual(completed);
  await page.screenshot({path:info.outputPath('campaign-progress-import.png')});
  await page.reload();await screen(page,'MainMenuScreen');await campaign(page);
  expect(await backup(page)).toEqual(completed);
  const future=Buffer.from(completed);future.writeUInt32BE(2,4);
  const mismatched=Buffer.from(completed);mismatched[12]^=1; // campaign identity
  for(const invalid of [completed.subarray(0,3),completed.subarray(0,completed.length-1),future,mismatched]) {
    await restore(page,invalid);await expect.poll(async()=>(await state(page)).import).toBe('invalid');
    expect(await backup(page)).toEqual(completed);
  }
  await restore(page,initial);await expect.poll(async()=>(await state(page)).import).toBe('succeeded');
  expect(await backup(page)).toEqual(completed); // importing an older backup cannot erase progress
});

for(const recovery of ['retry','discard']) test(`campaign persistence failure preserves the durable backup with ${recovery}`,async({page,context},info)=>{
  await campaign(page);const initial=await backup(page);
  await clickControl(page,'exit');await screen(page,'MainMenuScreen');
  const original=await stored(page);expect(original).not.toBeNull();
  await campaign(page);
  await page.evaluate(()=>{
    window.campaignQuota=true;
    const put=IDBObjectStore.prototype.put;
    IDBObjectStore.prototype.put=function(...args){
      if(window.campaignQuota)throw new DOMException('Injected quota exhaustion','QuotaExceededError');
      return put.apply(this,args);
    };
  });
  const completed=completedFirst(initial);
  await restore(page,completed);await expect.poll(async()=>(await state(page)).import).toBe('failed');
  await screen(page,'CampaignMenuScreen');
  expect(await backup(page)).toEqual(completed);
  await page.screenshot({path:info.outputPath('campaign-persistence-failure.png')});
  const recovered=await context.newPage();await recovered.goto(gameURL());await screen(recovered,'MainMenuScreen');
  expect(await stored(recovered)).toEqual(original);await recovered.close();
  await page.evaluate(()=>window.campaignQuota=false);
  if(recovery==='retry') {
    await clickControl(page,'retry');await expect.poll(async()=>(await state(page)).import).toBe('succeeded');
  } else {
    await clickControl(page,'exit');await screen(page,'MainMenuScreen');
    await expect.poll(async()=>(await state(page)).persistence).toBe('persisted');
  }
  await page.reload();await screen(page,'MainMenuScreen');await campaign(page);
  expect(await backup(page)).toEqual(recovery==='retry'?completed:initial);
});

test('leaving a new campaign waits for persistence and discard removes its uncommitted file',async({page})=>{
  await campaign(page);
  await page.evaluate(()=>{
    window.campaignQuota=true;
    const put=IDBObjectStore.prototype.put;
    IDBObjectStore.prototype.put=function(...args){
      if(window.campaignQuota)throw new DOMException('Injected quota exhaustion','QuotaExceededError');
      return put.apply(this,args);
    };
  });
  await clickControl(page,'exit');
  await expect.poll(async()=>(await state(page)).import).toBe('failed');
  await screen(page,'CampaignMenuScreen');
  expect(await stored(page)).not.toBeNull();
  await page.evaluate(()=>window.campaignQuota=false);
  await clickControl(page,'exit');await screen(page,'MainMenuScreen');
  await expect.poll(async()=>(await state(page)).persistence).toBe('persisted');
  await page.reload();await screen(page,'MainMenuScreen');
  expect(await stored(page)).toBeNull();
});
