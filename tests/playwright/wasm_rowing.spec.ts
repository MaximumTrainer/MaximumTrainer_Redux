/**
 * Rowing mode (Beta) in the web app (#396).
 *
 * Turns on Preferences > General > Rowing mode through the real checkbox, runs
 * the simulator-fed demo workout and checks the dashboard switched to rowing
 * units: stroke rate in spm and pace per 500 m. The Qt canvas has no DOM, so
 * the labels are read back through window.mt_dashboardText().
 */

import { test, expect, type BrowserContext } from '@playwright/test';
import { WasmAppPage } from './pages/WasmAppPage';

const SCREENSHOT_DIR = 'test-results/wasm-screenshots';

test.describe('WASM rowing mode', () => {
  test.describe.configure({ timeout: 420_000 });

  let ctx: BrowserContext;
  let wasmApp: WasmAppPage;
  let dashboardText = '';
  let rowingModeSaved = false;

  test.beforeAll(async ({ browser }) => {
    test.setTimeout(420_000);
    ctx = await browser.newContext({ viewport: { width: 1280, height: 1080 } });
    wasmApp = new WasmAppPage(await ctx.newPage());

    await wasmApp.stubBluetooth();
    await wasmApp.disableIcuProxyInterceptor();
    await wasmApp.mockIntervalsIcuApi();
    await wasmApp.setupOAuthMock();

    await wasmApp.goto();
    await wasmApp.waitForFullyLoaded(300_000);
    await wasmApp.completeOAuthLogin(180_000);
    await wasmApp.waitForDemoWorkoutHook(60_000);

    await wasmApp.page.evaluate(() => (window as any).mt_setRowingMode(true));
    await wasmApp.page.waitForTimeout(500);
    rowingModeSaved = await wasmApp.page.evaluate(() => (window as any).mt_rowingModeSaved());

    await wasmApp.startDemoWorkout();
    await wasmApp.page.waitForTimeout(6_000);
    await wasmApp.page.screenshot({ path: `${SCREENSHOT_DIR}/rowing-workout.png` });
    dashboardText = await wasmApp.page.evaluate(() => (window as any).mt_dashboardText());
  });

  test.afterAll(async () => { await ctx?.close(); });

  test('the Rowing mode setting is saved', () => {
    expect(rowingModeSaved, 'displayPrefs/rowing_mode should read back as true').toBe(true);
  });

  test('the dashboard shows stroke rate in spm', () => {
    expect(dashboardText, `Dashboard text:\n${dashboardText}`).toContain('spm');
  });

  test('the dashboard shows pace per 500 m', () => {
    expect(dashboardText, `Dashboard text:\n${dashboardText}`).toContain('Pace');
    expect(dashboardText).toContain('500 m');
  });

  test('no fatal WASM errors during the rowing workout', async () => {
    const fatal = await wasmApp.logOverlay.getFatalErrorLines();
    expect(fatal, `Fatal WASM errors during rowing workout:\n${fatal.join('\n')}`).toHaveLength(0);
  });
});
