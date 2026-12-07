const {test, expect} = require('@playwright/test');
const {openRuntimeHost} = require('./runtime-host');

test('WebAssembly decodes exact WebP and normalized PNG pixels', async ({page}) => {
  test.setTimeout(180000);
  await openRuntimeHost(page, `
    <!doctype html><canvas id="canvas"></canvas><script>
    window.imageResult=null;
    var Module={noInitialRun:true,canvas:document.getElementById('canvas'),
      onAbort:reason=>window.imageResult={error:String(reason)},
      preRun:[()=>{
        FS.mkdirTree('/tmp/image-profile');
        ENV.GLOB2_USER_DATA_DIR='/tmp/image-profile';
        ENV.GLOB2_TEST_SOURCE_ROOT='/';
        ENV.GLOB2_TEST_ARTIFACTS_ROOT='/tmp/image-evidence';
      }],
      async onRuntimeInitialized(){
        try {
          const code=await Module.start(['--test-suite=ImageAssets','--reporters=junit','--out=/tmp/image-tests.xml']);
          const report = FS.readFile('/tmp/image-tests.xml', {encoding:'utf8'});
          const xml = new DOMParser().parseFromString(report, 'application/xml');
          const cases = [...xml.querySelectorAll('testcase')];
          window.imageResult = {
            code: code ?? 0,
            failed: cases.filter(c => c.querySelector('failure, error')).map(c => c.getAttribute('name')),
            passed: cases.filter(c => !c.querySelector('failure, error, skipped'))
                         .map(c => c.getAttribute('name')),
          };
        } catch(error){window.imageResult={error:String(error)};}
      }};
    </script><script src="/script-tests.js"></script>`);
  await page.waitForFunction(() => window.imageResult !== null);
  const result=await page.evaluate(() => window.imageResult);
  expect(result.error).toBeUndefined();
  expect(result.code).toBe(0);
  expect(result.failed).toEqual([]);
  // Check the cross-platform contract by name so additional native tests can
  // join the WebAssembly suite without changing the browser wrapper.
  expect(result.passed).toEqual(expect.arrayContaining([
    'block compression follows the requested format and skips what it cannot encode',
    'the SSE4.1 encoders match the portable ones where the CPU runs them',
    'prepared image adoption separates shared pixels and transfers exclusive pixels',
    'the renderer memory report counts the decoded pixels surfaces hold',
    'the renderer memory report carries the process footprint where the platform measures it',
    'mip preparation preserves padded alpha weighted integer filtering',
    'WebP decoder preserves exact RGBA including transparent RGB',
    'Q90 lossy WebP preserves dimensions and exact alpha',
    '16-bit RGBA rounds normalized channels to the exporter reference',
    'WebP artwork lookup preserves directories without PNG alternatives',
  ]));
});
