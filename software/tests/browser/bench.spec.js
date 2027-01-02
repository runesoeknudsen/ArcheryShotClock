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
    // matches the announced 250 ms beep and 200 ms gap. The timing comes from
    // the trace the core itself wrote, which is exact; the bounds tolerate one
    // late loop step on a busy machine, which the core re-syncs from without
    // drifting. They are still tight enough that a wrong pattern, a merged
    // pair of beeps or a missing edge fails.
    const edges = result.edges.filter(edge => edge.t <= 1400);
    expect(edges.length).toBeGreaterThanOrEqual(2);
    expect(edges[0].on).toBe(true);

    // The count and countdown come from the trace, which is complete even
    // when the browser stalls: left counts down 2 then 1 over two beeps.
    const records = parseLog(result.log);
    const soundEdges = records.filter(record => record.r === 'SOUND');
    expect(soundEdges.length).toBe(4);
    expect(soundEdges[0].left).toBe(2);
    expect(soundEdges[0].of).toBe(2);
    expect(soundEdges[1].on).toBe(false);
    expect(soundEdges[1].left).toBe(1);
    expect(soundEdges[3].on).toBe(false);
    expect(soundEdges[3].left).toBe(0);

    const firstBeep = soundEdges[1].t - soundEdges[0].t;
    expect(firstBeep).toBeGreaterThanOrEqual(100);
    expect(firstBeep).toBeLessThanOrEqual(450);
    const gap = soundEdges[2].t - soundEdges[1].t;
    expect(gap).toBeGreaterThanOrEqual(80);
    expect(gap).toBeLessThanOrEqual(320);

    // The whole two-beep signal: 250 + 200 + 250 = 700 ms nominal.
    const total = soundEdges[3].t - soundEdges[0].t;
    expect(total).toBeGreaterThanOrEqual(450);
    expect(total).toBeLessThanOrEqual(1000);

    // The trace the serial monitor would show carries the same story.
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

    // The count comes from the trace, which is complete even when the browser
    // stalls; the sampled span tolerates one late loop step.
    const records = parseLog(result.log);
    const soundRises = records.filter(record => record.r === 'SOUND' && record.on);
    expect(soundRises.length).toBe(5);
    soundRises.forEach((record, index) => {
      expect(record.left).toBe(5 - index);
      expect(record.of).toBe(5);
    });

    const rises = result.edges.filter(edge => edge.on).map(edge => edge.t);
    expect(rises.length).toBeGreaterThanOrEqual(3);
    // Five beeps at one beep plus one gap apart: 4 × 450 = 1800 ms nominal.
    const span = rises[rises.length - 1] - rises[0];
    expect(span).toBeGreaterThanOrEqual(1300);
    expect(span).toBeLessThanOrEqual(2300);

    const signal = records.find(record => record.r === 'SIGNAL' && record.code === 'EMERGENCY');
    expect(signal.beeps).toBeGreaterThanOrEqual(5);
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

  test('a two-minute break warns at its start with the tone and red panel', async ({ page }) => {
    const result = await page.evaluate(async () => {
      return window.__bench.run({
        session: {
          mode: 'IND_NONALT',
          eventClass: 'ANNOUNCED',
          arrowsPerEnd: 3,
          autoScoring: true,
          waves: 1,
          breakEnabled: true,
          breakAfterEnds: 1,
          breakMinutes: 2
        },
        beepMs: 250,
        gapMs: 200,
        virtual: true,
        runMs: 222000,
        at: [
          { atMs: 200, action: 'start' },
          { atMs: 101000, action: 'next_end' }
        ]
      });
    });

    const records = parseLog(result.log);

    // The warning is a project signal, not an Article 11.3 beep count: the
    // RULE record says so, and the tone appears as SOUND edges, never as a
    // SIGNAL code.
    const warning = records.find(record => record.r === 'RULE' && record.what === 'break_warning');
    expect(warning.reason).toBe('two minutes remaining');
    expect(records.some(record => record.r === 'SIGNAL' && record.code === 'BREAK_WARNING')).toBe(false);

    // The tone is the only one-of-one sound after the break starts: one
    // rising edge, one falling edge, three seconds apart (virtual clock, so
    // exact). A two-minute break starts already on the warning line, so the
    // tone sounds within the first loop step of the break.
    const breakEntry = records.find(record => record.r === 'RULE' && record.what === 'break');
    const toneRise = records.find(record => record.r === 'SOUND' && record.on && record.of === 1 && record.t > breakEntry.t);
    const toneFall = records.find(record => record.r === 'SOUND' && !record.on && record.t > toneRise.t);
    expect(toneFall.t - toneRise.t).toBe(3000);
    expect(toneRise.t - breakEntry.t).toBeLessThanOrEqual(100);

    // When the break has run out the warning is cleared and the next end is
    // ready, counted.
    const finalState = await page.evaluate(() => window.__demoEngine.rawState());
    expect(finalState.phase).toBe('IDLE');
    expect(finalState.breakWarning).toBe(false);
    expect(finalState.end).toBe(2);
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
