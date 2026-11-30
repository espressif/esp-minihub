'use strict';
/*
 * Catalog-derived rule/scene actions (dwDeriveRuleActions / aliases).
 * Loads only device_widgets.js — no full console boot.
 */
const { test } = require('node:test');
const assert = require('node:assert');
const fs = require('node:fs');
const path = require('node:path');
const vm = require('node:vm');

const WEB_JS = process.env.MINIHUB_WEB_JS;
const CATALOG = JSON.parse(fs.readFileSync(process.env.MINIHUB_TEST_CATALOG, 'utf8'));

function boot() {
    const sandbox = {
        console,
        document: {
            getElementById() { return null; },
            createElement() { return {}; },
            querySelector() { return null; },
            querySelectorAll() { return []; },
            addEventListener() {},
        },
        window: {},
        fetch: async () => ({ ok: false }),
        setTimeout: () => 0,
        clearTimeout() {},
    };
    sandbox.window = sandbox;
    const ctx = vm.createContext(sandbox);
    vm.runInContext(
        fs.readFileSync(path.join(WEB_JS, 'device_widgets.js'), 'utf8'),
        ctx,
        { filename: 'device_widgets.js' }
    );
    vm.runInContext(`dwCatalog = ${JSON.stringify(CATALOG)};`, ctx);
    return {
        run: (code) => vm.runInContext(code, ctx),
        call: (name, ...args) => {
            sandbox.__args = args;
            return vm.runInContext(
                `${name}.apply(null, globalThis.__args)`,
                ctx
            );
        },
    };
}

function keysOf(defs) {
    return (defs || []).map((d) => d.key || d.cmd);
}

test('light with power+brightness derives turn_on/off and set brightness', () => {
    const c = boot();
    const live = {
        power: { value: 'on', access: 'RW', visible: true },
        brightness: { value: 80, access: 'RW', visible: true },
    };
    const defs = c.run(`dwDeriveRuleActions('light', ${JSON.stringify(live)},
        dwCatalogDeviceForType('light'))`);
    const keys = keysOf(defs);
    assert.ok(keys.includes('turn_on'), keys);
    assert.ok(keys.includes('turn_off'), keys);
    assert.ok(keys.includes('set:brightness'), keys);
    assert.ok(!keys.includes('set:hue'), keys);
    const bright = defs.find((d) => d.key === 'set:brightness');
    assert.strictEqual(bright.cmd, 'set');
    assert.strictEqual(bright.param, 'brightness');
    assert.strictEqual(bright.value, true);
});

test('air-conditioner mode is a set action when live', () => {
    const c = boot();
    const live = {
        power: { value: 'on', access: 'RW', visible: true },
        mode: { value: 'cool', access: 'RW', visible: true },
        target_temp: { value: 26, access: 'RW', visible: true },
    };
    const defs = c.run(`dwDeriveRuleActions('air-conditioner', ${JSON.stringify(live)},
        dwCatalogDeviceForType('air-conditioner'))`);
    const keys = keysOf(defs);
    assert.ok(keys.includes('set:mode'), keys);
    assert.ok(keys.includes('set:target_temp'), keys);
    assert.ok(keys.includes('turn_on'), keys);
});

test('sensor with only readable params yields no actions', () => {
    const c = boot();
    const live = {
        temperature: { value: 21, access: 'R', visible: true },
        humidity: { value: 40, access: 'R', visible: true },
    };
    const defs = c.run(`dwDeriveRuleActions('sensor_temp_humidity', ${JSON.stringify(live)},
        dwCatalogDeviceForType('sensor_temp_humidity'))`);
    assert.strictEqual(keysOf(defs).length, 0, JSON.stringify(keysOf(defs)));
});

test('curtain gets open/close/stop even without extra params', () => {
    const c = boot();
    const live = {
        position: { value: '50', access: 'RW', visible: true },
    };
    const defs = c.run(`dwDeriveRuleActions('curtain', ${JSON.stringify(live)},
        dwCatalogDeviceForType('curtain'))`);
    const keys = keysOf(defs);
    assert.ok(keys.includes('open'), keys);
    assert.ok(keys.includes('close'), keys);
    assert.ok(keys.includes('stop'), keys);
    assert.ok(keys.includes('set:position'), keys);
});

test('dwRuleActionMatch finds set by param among several set keys', () => {
    const c = boot();
    const hit = c.run(`(function () {
        const defs = dwDeriveRuleActions('light', {
            power: { value: 'on', access: 'RW', visible: true },
            brightness: { value: 1, access: 'RW', visible: true },
            cct: { value: 4000, access: 'RW', visible: true }
        }, dwCatalogDeviceForType('light'));
        const a = dwRuleActionMatch(defs, {
            cmd: 'set', params: { parameter: 'brightness', brightness: 10, value: 10 }
        });
        return { aParam: a && a.param, aKey: a && a.key };
    })()`);
    assert.strictEqual(hit.aParam, 'brightness');
    assert.strictEqual(hit.aKey, 'set:brightness');
});
