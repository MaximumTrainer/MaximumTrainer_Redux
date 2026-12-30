/**
 * A workout ridden in the browser on a fake smart trainer: its readings reach
 * the dashboard, the workout's clock runs and the trainer gets its target.
 */
import { test, expect } from '@playwright/test';
import { WasmAppPage } from './pages/WasmAppPage';
import { addFakeTrainer } from './fake-trainer';

const WIDTH = 1280;
const HEIGHT = 900;

test('a workout on a Bluetooth trainer', async ({ browser }) => {
  test.setTimeout(420_000);
  const context = await browser.newContext({ viewport: { width: WIDTH, height: HEIGHT } });
  const page = await context.newPage();
  const errors: string[] = [];
  page.on('pageerror', (error) => errors.push(error.message));
  const app = new WasmAppPage(page);
  await addFakeTrainer(page);
  await app.mockIntervalsIcuApi();
  await app.setupOAuthMock();
  await app.goto();
  await app.waitForFullyLoaded(300_000);
  await app.completeOAuthLogin(180_000);
  await app.waitForDemoWorkoutHook(60_000);
  await page.waitForTimeout(2_000);

  const trainer = () => page.evaluate(() => {
    const { asked, target, watts, commands } = (window as any).fakeTrainer;
    return { asked, target, watts, commands };
  });
  const dashboard = () => page.evaluate(() => (window as any).mt_dashboardText() as string);

  await page.mouse.click(420, 257);                    // a workout of the list
  await page.waitForTimeout(500);
  await page.mouse.click(WIDTH - 82, HEIGHT - 43);     // Start workout
  await page.waitForTimeout(2_000);
  await page.mouse.click(754, 475);                    // Select Device
  await expect.poll(async () => (await trainer()).asked, { timeout: 20_000 }).toBe(1);
  await expect.poll(dashboard, { timeout: 30_000 }).toContain('workout windows: 1');
  await expect.poll(dashboard, { timeout: 20_000 }).toMatch(/^88$/m);   // its cadence

  await page.keyboard.press('Space');                  // start
  await expect.poll(async () => (await trainer()).target, { timeout: 30_000 }).toBeGreaterThan(50);
  await page.waitForTimeout(8_000);
  await page.screenshot({ path: 'test-results/wasm-screenshots/trainer-ride.png' });
  const { target, watts, commands } = await trainer();
  // Request Control, then target powers in reach of the warm-up: 0x05 and two bytes.
  expect(commands[0]).toEqual([0]);
  for (const [opcode, low, high] of commands.slice(1)) {
    expect(opcode).toBe(5);
    expect(low + 256 * high).toBeLessThan(200);
  }
  expect(Math.abs(watts - target)).toBeLessThan(10);
  expect(errors).toEqual([]);
  await context.close();
});
