'use strict';

const assert = require('node:assert/strict');
const {preset, weighted, reference} = require('./model.js');

function near(actual, expected, label, tolerance = 1e-9) {
    assert.ok(Math.abs(actual - expected) <= tolerance, `${label}: expected ${expected}, got ${actual}`);
}

function checkModel() {
    // Fixture offsets are fractions of the original 57 cm reach, even when testing other settings.
    const left = (x, y) => ({x: -19.11 + 57 * x, y: -14.04 + 57 * y});
    const right = (x, y) => ({x: 19.11 + 57 * x, y: -14.04 + 57 * y});
    const mirror = ({x, y}) => ({x: -x, y});
    const cases = [
        // Left X/Y, right X/Y, expected degrees. Swapping and reflecting covers the other hand.
        [0, 0, 0, 0, 0],
        [0, 0, 0, 1, 35],
        [0, 0, 0, -1, -35],
        [0, 0, -1, 0, 50],
        [0, 0, 1, 0, 0],
        [0, 0, 0, 0.25, 5.46875],
        [0, 0, 0, 0.5, 17.5],
        [0, 0, -0.5, 0.5, 34],
        [0, 0, -0.5, 0, 25],
        [0, 0, -0.5, -0.25, -5.46875],
        [0, 0, 0, -0.5, -17.5],
        [0, 0, -0.5, -0.5, -34],
        [0, 0, -1.5, -1, -42.5],
        [-0.5, 0, -0.5, -0.5, -17.5],
        [-0.5, 0, -1, -0.5, -34],
        [1, 0, 0.5, 0, -25],
        [1, 0, 1, 0, 0],
        [1, 0, 1.5, 0, 0],
        [0.5, 0, 0.75, 0, 0],
        [0, 1, 0, 1, 0],
        [0, -1, 0, -1, 0],
        [1, 0, -1, 0, 0],
        [-1, 0, 1, 0, 0],
    ];
    for (const [lx, ly, rx, ry, expected] of cases) {
        const label = `L(${lx}, ${ly}) R(${rx}, ${ry})`;
        near(weighted(left(lx, ly), right(rx, ry)).yaw, expected, label);
        near(weighted(left(-rx, ry), right(-lx, ly)).yaw, -expected, `mirror ${label}`);
    }

    // At the quarter points the multiplier is ±11/16, applied after outward cancellation.
    for (const [y, expected] of [[-0.125, 11 / 32], [-0.25, 0], [-0.375, -11 / 32]]) {
        const result = weighted(left(-0.25, 0), right(-0.75, y));
        near(result.delta[2], expected, `lateral delta at ${y}`);
        if (y === -0.25) near(result.weight[2], 0, 'centre has no lateral weight');
    }

    const mixed = weighted(left(0.5, -0.5), right(-0.5, 0.25));
    const firstYaw = mixed.yaw;
    // The four weights sum to 424/256, plus 27/256 for neutral.
    near(mixed.neutral, 27 / 256, 'neutral weight');
    for (const [channel, expected] of Object.entries({
        delta: [0.25, 0.5, 0.5, 0.5],
        weight: [5 / 32, 0.5, 0.5, 0.5],
        contribution: [1400 / 451, 4480 / 451, 6400 / 451, 6400 / 451],
    })) {
        assert.equal(mixed[channel].length, 4);
        expected.forEach((value, i) => near(mixed[channel][i], value, `${channel} ${'FBWE'[i]}`));
    }
    near(mixed.yaw, 18680 / 451, 'four active directions');

    const tuned = {...preset, forward: 24, backward: 12, inward: 35, reach: 38};
    for (const [x, y, limit] of [[0, 0.5, 24], [0, -0.5, -12], [-0.5, 0, 35]]) {
        // 28.5 cm is now three quarters of the reach, with weight 27/32.
        near(weighted(left(0, 0), right(x, y), tuned).yaw, limit * 27 / 32, 'tuned right');
        near(weighted(left(-x, y), right(0, 0), tuned).yaw, -limit * 27 / 32, 'tuned left');
    }
    const centred = {...tuned, zoneCenter: 0, zoneWidth: 57};
    near(weighted(left(0, 0), right(-0.5, 0), centred).yaw, 0, 'centre on shoulders');
    near(weighted(left(0, 0), right(-0.5, 0.25), centred).delta[2], 33 / 64, 'zone in cm at shorter reach');
    console.log(`PASS weighted: ${cases.length} poses and mirrors, contributions, tuning`);

    const zero = reference({x: -20, y: -14}, {x: 20, y: 14});
    near(zero.midpoint, 0, 'zero midpoint');
    near(zero.yaw, 18, 'difference wins at origin');
    const tie = reference({x: 20, y: -30}, {x: 30, y: 40});
    near(tie.midpoint, -45, 'limited midpoint');
    near(tie.difference, 45, 'opposing difference');
    near(tie.yaw, -45, 'midpoint wins tie');
    const reversal = x => [{x: -5, y: 20}, {x, y: 50}];
    for (const [x, oldYaw, newYaw] of [[29, 19.29, 11.62], [30, -19.65, 11.96]]) {
        near(reference(...reversal(x)).yaw, oldYaw, `reference at X=${x}`, 0.01);
        near(weighted(...reversal(x)).yaw, newYaw, `weighted at X=${x}`, 0.01);
    }
    console.log('PASS reference: zero midpoint, opposing tie, 1 cm reversal in both models');

    function sweep(label, pose) {
        let previous;
        let peak = 0;
        for (let i = -1500; i <= 1500; ++i) {
            const [l, r] = pose(i / 1000);
            const {yaw, contribution} = weighted(l, r);
            const sample = `${label} at ${i / 1000}`;
            assert.ok(Math.abs(yaw) <= 50 + 1e-9, `${sample}: invalid yaw ${yaw}`);
            near(contribution.reduce((a, b) => a + b), yaw, `${sample} contribution sum`);
            near(weighted(mirror(r), mirror(l)).yaw, -yaw, `${sample} mirror`);
            if (previous !== undefined)
                peak = Math.max(peak, Math.abs(yaw - previous));
            previous = yaw;
        }
        // Each step changes at most one axis by 0.001 reach, with no display smoothing.
        assert.ok(peak < 0.2, `${label}: jump of ${peak} degrees`);
        console.log(`PASS ${label}: max step ${peak.toFixed(5)} degrees`);
    }
    sweep('forward/backward, zero and saturation', t => [left(0, 0), right(0, t)]);
    sweep('forward cancellation', t => [left(0, 0.5), right(0, t)]);
    sweep('outward cancellation', t => [left(0.5, 0), right(t, 0)]);
    sweep('opposing contributions', t => [left(0, 0), right(-0.5, t)]);
    sweep('crossing and coincidence', t => [{x: 0, y: 15}, {x: 57 * t, y: 15}]);
    sweep('reference reversal path', t => reversal(29.5 + t / 3));
    near(weighted(left(0.5, -0.5), right(-0.5, 0.25)).yaw, firstYaw, 'repeat pose');
    console.log('PASS pose history independence');
}

checkModel();

// Run "node check.cjs chrome" or "node check.cjs msedge" with Playwright available for UI checks.
async function checkBrowser(channel) {
    const {chromium} = require('playwright');
    const {pathToFileURL} = require('node:url');
    const {join} = require('node:path');
    const url = pathToFileURL(join(__dirname, 'index.html')).href;
    const browser = await chromium.launch({channel});
    try {
        const page = await browser.newPage({offline: true, viewport: {width: 1440, height: 900}});
        const problems = [];
        page.on('pageerror', e => problems.push(e.message));
        page.on('request', r => { if (!r.url().startsWith('file:')) problems.push(r.url()); });
        page.on('console', m => { if (m.type() === 'error') problems.push(m.text()); });
        page.setDefaultTimeout(5000);
        const fill = (id, value) => page.fill('#' + id, String(value));
        const get = async id => Number(await page.inputValue('#' + id));
        const angle = async (id, selector = 'strong') =>
            parseFloat((await page.textContent('#' + id + ' ' + selector)).replace('−', '-').replace(',', '.'));
        const setPose = async (lx, ly, rx, ry) => {
            await fill('left-x', lx);
            await fill('left-y', ly);
            await fill('right-x', rx);
            await fill('right-y', ry);
        };
        const position = (panel, selector) => page.locator('#' + panel + ' ' + selector).evaluate(node => {
            const {e, f} = node.transform.baseVal.consolidate().matrix;
            return {x: e, y: -f};
        });
        async function expectHand(side, x, y) {
            near(await get(side + '-x'), x, side + ' X', .05);
            near(await get(side + '-y'), y, side + ' Y', .05);
            for (const id of ['new', 'old']) {
                const shown = await position(id, '.handle.' + side);
                near(shown.x, x, id + ' target X', .05);
                near(shown.y, y, id + ' target Y', .05);
            }
        }
        async function drag(panel, side, x, y, interrupt = false) {
            const start = await page.locator(`#${panel} .handle.${side}`).boundingBox();
            const end = await page.locator(`#${panel} .board`).evaluate((svg, [x, y]) => {
                const pt = new DOMPoint(x, -y).matrixTransform(svg.getScreenCTM());
                return [pt.x, pt.y];
            }, [x, y]);
            await page.mouse.move(start.x + start.width / 2, start.y + start.height / 2);
            await page.mouse.down();
            await page.mouse.move(...end, {steps: 6});
            if (interrupt) {
                await page.evaluate(() => window.dispatchEvent(new Event('blur')));
                await page.mouse.move(20, 20);
            }
            await page.mouse.up();
        }

        async function expectLimits(forward, backward, inward) {
            for (const [id, value] of Object.entries({forward, backward, inward})) {
                assert.equal(await get(id), value, id);
                const slider = await page.locator('#' + id + '-range').evaluate(el =>
                    [Number(el.min), el.valueAsNumber, Number(el.max)]);
                assert.deepEqual(slider, [0, value, 90], id + ' slider');
            }
        }

        async function expectZone(center, width) {
            assert.equal(await get('zoneCenter'), center);
            assert.equal(await get('zoneWidth'), width);
            near((await position('new', '#zone')).y, -14.04 + center, 'zone centre Y', .001);
            const rect = await page.locator('#zone rect').evaluate(el => [el.y.baseVal.value, el.height.baseVal.value]);
            assert.deepEqual(rect, [-width / 2, width]);
        }

        const legacy = 'left-x=-19.11&left-y=-14.04&right-x=-9.39&right-y=-42.54&forward=30&backward=30&inward=45&reach=57&speed=8&smooth=0';
        await page.goto(url + '#' + legacy);
        await expectLimits(30, 30, 45);
        await expectHand('right', -9.39, -42.54);
        await expectZone(-14.25, 28.5);
        assert.equal(await get('speed'), 8);
        assert.equal(await page.isChecked('#smooth'), false);
        near(await angle('new'), -30, 'legacy pose with rear reversal');
        await page.goto('about:blank');
        await page.goto(url);
        await expectLimits(35, 35, 50);
        await expectZone(-14.25, 28.5);
        assert.equal(await page.locator('#old #zone').count(), 0);
        near(await angle('new'), 11.62, 'initial yaw', .01);
        await page.click('#smooth');
        await setPose(-19.11, -14.04, 19.11, -42.54);
        near(await angle('new'), -17.5, 'straight back');
        await drag('new', 'right', -9.39, -42.54);
        near(await angle('new'), -34, 'rear drag to the left', .05);
        await setPose(-19.11, -14.04, -9.39, -14.04);
        const referenceYaw = await angle('old');
        near(await angle('new'), 25, 'front edge');
        await fill('zoneWidth', 57);
        near(await angle('new'), 13.66, 'wider transition');
        await fill('zoneCenter', 0);
        near(await angle('new'), 0, 'centre on shoulders');
        for (const key of ['zoneCenter', 'zoneWidth'])
            await page.press('#' + key + '-range', 'ArrowRight');
        await expectZone(.25, 57.25);
        await fill('reach', 38);
        await page.reload();
        await expectZone(.25, 57.25);
        await expectHand('right', -9.39, -14.04);
        near(await angle('old'), referenceYaw, 'zone and reach do not affect reference');
        for (const width of [0, -1]) {
            await fill('zoneWidth', width);
            await page.press('#zoneWidth', 'Enter');
            await expectZone(.25, 57.25);
        }
        await page.click('#reset');
        await expectZone(-14.25, 28.5);
        console.log('PASS browser: legacy pose, rear drag, zone controls, projection, validation, reload and reset');
        await page.click('#smooth');
        await drag('new', 'left', 45, -35);
        await expectHand('left', 45, -35);
        await drag('old', 'right', -70, -50, true);
        await expectHand('right', -70, -50);
        assert.equal(await page.locator('.handle.right.beyond').count(), 2);
        await page.reload();
        await expectHand('left', 45, -35);
        await expectHand('right', -70, -50);
        assert.equal(await page.isChecked('#smooth'), false);
        console.log('PASS browser: shared drags, crossing, blur, unreachable targets and reload');

        await setPose(0, 25, 0, 25);
        await page.click('#right');
        await drag('new', 'right', -30, 0);
        await expectHand('right', -30, 0);
        await expectHand('left', 0, 25);
        await fill('right-x', 0);
        await fill('right-y', 25);
        await page.click('#left');
        await drag('new', 'left', 150, 100);
        await expectHand('right', 0, 25);
        await page.reload();
        await expectHand('left', 93, 73);
        await page.setViewportSize({width: 1000, height: 850});
        await drag('old', 'left', -25, 15);
        await expectHand('left', -25, 15);
        console.log('PASS browser: either coincident target, outside release, reload, resize and recapture');

        await setPose(-19.11, -14.04, 19.11, -14.04);
        const folded = await position('new', '.hand.left .elbow');
        await setPose(-19.11, -14.05, 19.11, -14.05);
        const moved = await position('new', '.hand.left .elbow');
        assert.ok(Math.hypot(moved.x - folded.x, moved.y - folded.y) < .1, 'elbow jumped through shoulder');
        await setPose(-19.11, -30, 19.11, -30);
        assert.ok((await position('new', '.hand.left .elbow')).x < -19.11);
        assert.ok((await position('new', '.hand.right .elbow')).x > 19.11);
        await setPose(-19.11, 44, 19.11, 44);
        assert.equal(await page.locator('.handle.beyond').count(), 4);
        near((await position('new', '.hand.right .wrist')).y, 42.96, 'endpoint stops at reach', .001);
        await expectHand('right', 19.11, 44);
        console.log('PASS browser: folded arm, outward elbows, shortfall and endpoint');

        // The original reversal exceeds the schematic reach. Also test a reachable pair.
        await setPose(-12, 10, 24, 34);
        for (const [x, oldYaw, newYaw] of [[24, 15.43, 13.15], [25, -16.46, 13.32]]) {
            await fill('right-x', x);
            assert.equal(await page.locator('.handle.beyond').count(), 0);
            near(await angle('old'), oldYaw, 'reachable reference');
            near(await angle('new'), newYaw, 'reachable weighted');
        }
        console.log('PASS browser: reachable reversal on both panels, 1 cm apart');

        await setPose(-5, 20, 29, 50);
        near(await angle('old'), 19.29, 'before reversal');
        await fill('right-x', 30);
        await page.reload();
        near(await angle('old'), -19.65, 'after immediate reload');
        near(await angle('new'), 11.96, 'new target');
        await page.focus('#forward-range');
        await page.keyboard.press('Home');
        assert.equal(await get('forward'), 0);
        assert.ok((await angle('new')) < 0);
        near(await angle('old'), -19.65, 'reference isolated');
        await page.click('#smooth');
        await fill('speed', .1);
        await fill('forward', 50);
        assert.ok((await angle('new', '.current')) < (await angle('new')), 'expected display lag');
        await page.waitForFunction(() => parseFloat(document.querySelector('#new .current').textContent) >= 1);
        await page.click('#smooth');
        near(await angle('new', '.current'), await angle('new'), 'bypass');
        await page.reload();
        assert.equal(await get('forward'), 50);
        assert.equal(await get('speed'), .1);
        console.log('PASS browser: live tuning, sign reversal, independent reference, smoothing and bypass');

        await fill('reach', 0);
        await page.press('#reach', 'Enter');
        assert.equal(await get('reach'), 57);
        await fill('forward', 30);
        await fill('backward', 30);
        await fill('inward', 45);
        await page.reload();
        await expectLimits(30, 30, 45);
        await expectHand('left', -5, 20);
        await expectHand('right', 30, 50);
        near(await angle('new'), 10.23, 'previous preset restored');
        await page.click('#reset');
        await expectLimits(35, 35, 50);
        console.log('PASS browser: default angles, unchanged ranges, saved 30/30/45 and reset');
        await expectHand('left', -15, 12);
        await expectHand('right', 31, 34);
        const invalid = new URLSearchParams('left-x=92&left-y=0&right-x=0&right-y=0&forward=40&backward=15&inward=30&reach=0&speed=8&smooth=1');
        for (const hash of ['garbage', invalid.toString(), legacy + '&zoneCenter=0',
                            legacy + '&zoneCenter=0&zoneWidth=0', '']) {
            await page.goto('about:blank');
            await page.goto(url + '#' + hash);
            await expectLimits(35, 35, 50);
            await expectZone(-14.25, 28.5);
            assert.equal(await get('left-x'), -15);
            assert.equal(await get('reach'), 57);
            assert.equal(await page.isChecked('#smooth'), true);
        }
        await page.setViewportSize({width: 320, height: 740});
        assert.ok(await page.evaluate(() => [...document.querySelectorAll('input')].every(input => {
            const box = input.closest('.box').getBoundingClientRect();
            const field = input.getBoundingClientRect();
            return field.left >= box.left && field.right <= box.right && box.right <= innerWidth;
        })), 'controls clipped by a narrow panel');
        assert.deepEqual(problems, []);
        console.log('PASS browser: invalid edits, reset, corrupt or missing fragment, narrow controls, offline');
    } finally {
        await browser.close();
    }
}

if (process.argv[2]) checkBrowser(process.argv[2]).catch(error => {
    console.error(error);
    process.exitCode = 1;
});
