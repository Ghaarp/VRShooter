'use strict';

// Bench coordinates in cm. X right, Y forward, positive yaw to the left.
const preset = {
    halfWidth: 19.11, shoulderY: -14.04, reach: 57,
    forward: 35, backward: 35, inward: 50,
    zoneCenter: -14.25, zoneWidth: 28.5,
    smooth: true, speed: 10,
    left: {x: -15, y: 12}, right: {x: 31, y: 34},
};

function weighted(left, right, settings = preset) {
    const {halfWidth, shoulderY, reach, forward, backward, inward, zoneCenter, zoneWidth} = settings;
    const sat = value => Math.min(1, Math.max(0, value));
    const smoothStep = t => t * t * (3 - 2 * t);
    // Measure depth in centimetres from the neutral shoulder line, independent of reach.
    function lateralFactor(wrist) {
        const t = sat((wrist.y - (shoulderY + zoneCenter)) / zoneWidth + .5);
        return 2 * smoothStep(t) - 1;
    }

    const lx = (left.x + halfWidth) / reach;
    const rx = (right.x - halfWidth) / reach;
    const ly = (left.y - shoulderY) / reach;
    const ry = (right.y - shoulderY) / reach;

    // Forward, backward, left, right. Outward motion can only cancel inward pull.
    const delta = [
        sat(ry) - sat(ly),
        sat(-ly) - sat(-ry),
        Math.max(0, sat(-rx) - sat(-lx)) * lateralFactor(right),
        -Math.max(0, sat(lx) - sat(rx)) * lateralFactor(left),
    ];
    const limits = [forward, backward, inward, inward];
    const weight = delta.map(d => smoothStep(Math.abs(d)));
    // The neutral term keeps a small isolated displacement from taking full control.
    const neutral = weight.reduce((product, w) => product * (1 - w), 1);
    const total = weight.reduce((sum, w) => sum + w, neutral);
    const contribution = delta.map((d, i) => limits[i] * Math.sign(d) * weight[i] / total);
    const yaw = contribution.reduce((sum, angle) => sum + angle, 0);
    return {yaw, delta, weight, contribution, neutral};
}

// SpineIK.cpp at unit scale, before splitting the target across spine sections.
function reference(left, right) {
    const x = (left.x + right.x) / 2;
    const y = (left.y + right.y) / 2;
    const limit = degrees => Math.max(-45, Math.min(45, degrees));
    const midpoint = Math.abs(x) <= 1e-4 && Math.abs(y) <= 1e-4
        ? 0 : limit(-Math.atan2(x, y) * 180 / Math.PI);
    const difference = limit(45 * (right.y - left.y) / (0.7 * 100));
    const yaw = Math.abs(difference) > Math.abs(midpoint) ? difference : midpoint;
    return {yaw, midpoint, difference};
}

if (typeof module !== 'undefined') module.exports = {preset, weighted, reference};
