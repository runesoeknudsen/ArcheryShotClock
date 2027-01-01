const { test, expect } = require('@playwright/test');

// These tests run the same WASM core the device runs, through the bench page.
// The bench can drive the core in real time to measure what the field hears,
// or on a virtual clock to compress a whole end into milliseconds. The log it
// reads is the same NDJSON trace the serial monitor shows, so what is
// validated here is what an official could verify from a capture.

function parseLog(lines) {
  return lines
    .map(line => {
      try {
        return JSON.parse(line);
      } catch {
        return null;
      }
    })
    .filter(Boolean);
}

function edgesOf(records) {
  return records.filter(record => record.r === 'SOUND').map(record => ({ t: record.t, on: record.on }));
}

test.describe('bench: the browser runs the real core', () => {
  test.beforeEach(async ({ page }) => {
    await page.goto('/bench/');
    await page.waitForFunction(() => window.__benchReady === true);
  });

  test('sound edges follow the announced pattern in real time', async ({ page }) => {
    const result = await page.evaluate(async () => {
      return window.__bench.run({
        session: { mode: 'PRACTICE', practiceSeconds: 30 },
        beepMs: 250,
        gapMs: 200,
        realTime: true,
        runMs: 1500,
        at: [{ atMs: 0, action: 'start' }]
      });
    });

    // The occupy signal: two beeps. Edges alternate on/off and the spacing
    // matches the announced 250 ms beep and 200 ms gap. Tolerances are wide
    // enough for browser scheduling, tight enough that a wrong pattern, a
    // merged pair of beeps or a missing edge fails.
    const edges = result.edges.filter(edge => edge.t <= 1400);
    expect(edges.length).toBeGreaterThanOrEqual(4);
    expect(edges[0].on).toBe(true);

    const rises = edges.filter(edge => edge.on).map(edge => edge.t);
    const falls = edges.filter(edge => !edge.on).map(edge => edge.t);
    expect(rises.length).toBe(2);
    expect(falls.length).toBe(2);

    const firstBeep = falls[0] - rises[0];
    const gap = rises[1] - falls[0];
    expect(firstBeep).toBeGreaterThanOrEqual(150);
    expect(firstBeep).toBeLessThanOrEqual(350);
    expect(gap).toBeGreaterThanOrEqual(100);
    expect(gap).toBeLessThanOrEqual(300);

    // The whole two-beep signal: 250 + 200 + 250 = 700 ms nominal.
    const total = falls[1] - rises[0];
    expect(total).toBeGreaterThanOrEqual(550);
    expect(total).toBeLessThanOrEqual(850);

    // The trace the serial monitor would show carries the same story.
    const records = parseLog(result.log);
    const signal = records.find(record => record.r === 'SIGNAL' && record.code === 'OCCUPY_LINE');
    expect(signal.beeps).toBe(2);
    expect(signal.beep_ms).toBe(250);
    expect(signal.gap_ms).toBe(200);
  });

  test('emergency sounds five beeps in real time', async ({ page }) => {
    const result = await page.evaluate(async () => {
      return window.__bench.run({
        session: { mode: 'PRACTICE', practiceSeconds: 30 },
        beepMs: 250,
        gapMs: 200,
        realTime: true,
        runMs: 2600,
        at: [{ atMs: 0, action: 'emergency' }]
      });
    });

    const rises = result.edges.filter(edge => edge.on).map(edge => edge.t);
    expect(rises.length).toBe(5);
    // Five beeps at one beep plus one gap apart: 4 × 450 = 1800 ms nominal.
    const span = rises[4] - rises[0];
    expect(span).toBeGreaterThanOrEqual(1500);
    expect(span).toBeLessThanOrEqual(2100);

    const records = parseLog(result.log);
    const signal = records.find(record => record.r === 'SIGNAL' && record.code === 'EMERGENCY');
    expect(signal.beeps).toBeGreaterThanOrEqual(5);
    const soundRecords = records.filter(record => record.r === 'SOUND' && record.on);
    expect(soundRecords.length).toBe(5);
    soundRecords.forEach((record, index) => {
      expect(record.left).toBe(5 - index);
      expect(record.of).toBe(5);
    });
  });

  test('an automatic-scoring end replays correctly from the trace', async ({ page }) => {
    const result = await page.evaluate(async () => {
      return window.__bench.run({
        session: { mode: 'IND_NONALT', eventClass: 'ANNOUNCED', arrowsPerEnd: 3, autoScoring: true, waves: 1 },
        beepMs: 250,
        gapMs: 200,
        virtual: true,
        runMs: 102000,
        at: [{ atMs: 200, action: 'start' }]
      });
    });

    const records = parseLog(result.log);

    // The flow: occupy, start, then scoring straight after the end - with no
    // stop signal sounded in between, because the two stop beeps and the
    // three scoring beeps would run together into the emergency count.
    const signals = records.filter(record => record.r === 'SIGNAL');
    const codes = signals.map(record => `${record.code}:${record.beeps}`);
    expect(codes).toEqual(['OCCUPY_LINE:2', 'START:1', 'SCORING:3']);
    const scoring = signals[2];
    expect(scoring.beep_ms).toBe(250);
    expect(scoring.gap_ms).toBe(200);

    const rule = records.find(record => record.r === 'RULE' && record.what === 'scoring');
    expect(rule.reason).toBe('automatic');

    // Six rising edges in total: two occupy, one start, three scoring - and
    // the scoring beeps sit one beep plus one gap apart.
    const sounds = records.filter(record => record.r === 'SOUND' && record.on);
    expect(sounds.length).toBe(6);
    expect(sounds[3].left).toBe(3);
    expect(sounds[5].left).toBe(1);

    // The panel clock steps one second at a time, evenly. A skipped or
    // doubled second is visible to the eye on the field, so the boundaries
    // between displayed seconds must stay a second apart within tolerance.
    expect(result.secondChanges.length).toBeGreaterThan(80);
    const deltas = [];
    for (let index = 1; index < result.secondChanges.length; index++) {
      deltas.push(result.secondChanges[index].t - result.secondChanges[index - 1].t);
    }
    for (const delta of deltas) {
      expect(delta).toBeGreaterThanOrEqual(900);
      expect(delta).toBeLessThanOrEqual(1100);
    }

    // The end finished straight into scoring.
    const finalState = await page.evaluate(() => window.__demoEngine.rawState());
    expect(finalState.phase).toBe('SCORING');
    expect(finalState.finished).toBe(true);
  });

  test('a manual end still waits for the line to be clear', async ({ page }) => {
    const result = await page.evaluate(async () => {
      return window.__bench.run({
        session: { mode: 'IND_NONALT', eventClass: 'ANNOUNCED', arrowsPerEnd: 3, autoScoring: false, waves: 1 },
        beepMs: 250,
        gapMs: 200,
        virtual: true,
        runMs: 102000,
        at: [
          { atMs: 200, action: 'start' },
          { atMs: 101200, action: 'line_clear' }
        ]
      });
    });

    const records = parseLog(result.log);
    const signals = records.filter(record => record.r === 'SIGNAL');
    const codes = signals.map(record => `${record.code}:${record.beeps}`);
    expect(codes).toEqual(['OCCUPY_LINE:2', 'START:1', 'STOP:2', 'SCORING:3']);

    // Eight rising edges: the stop signal is present when scoring is manual.
    const sounds = records.filter(record => record.r === 'SOUND' && record.on);
    expect(sounds.length).toBe(8);
  });
});
