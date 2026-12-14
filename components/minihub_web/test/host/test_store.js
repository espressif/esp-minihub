'use strict';
const { test } = require('node:test');
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const vm = require('node:vm');

const source = fs.readFileSync(path.join(process.env.MINIHUB_WEB_JS, 'store.js'), 'utf8');

function render({ modules = [], packs = [], catalog = [], tab = 'installed', query = '' }) {
    const content = {};
    const ctx = vm.createContext({
        modules, packs, storeCatalog: catalog, storeTab: tab, storeQ: query,
        window: {}, t: key => key, esc: String,
        document: { querySelectorAll: () => [], getElementById: () => content },
    });
    vm.runInContext(source, ctx, { filename: 'store.js' });
    ctx.renderStore();
    return content.innerHTML;
}

const host = { id: 'zigbee', managed: false, installed: true, enabled: true };

test('Host RPC slots count as neither plugins nor install targets, even with catalog matches', () => {
    const modules = [host];
    const catalog = [{ id: host.id, type: 'module', installed: true }];
    const html = render({ modules, catalog });
    assert.match(html, /store.installed <span>0/);
    assert.match(html, /store.no_installed_items/);
    assert.doesNotMatch(html, /zigbee/);
    catalog[0].installed = false;
    assert.match(render({ modules, catalog, tab: 'avail' }), /store.no_install_items/);
    assert.deepEqual(modules, [host]);
});

test('an explicit unmanaged entry is never actionable even without a module snapshot', () => {
    const catalog = [{ ...host, type: 'module' }];
    assert.match(render({ catalog }), /store.no_installed_items/);
    catalog[0].installed = false;
    assert.match(render({ catalog, tab: 'avail' }), /store.no_install_items/);
});

test('installed plugins retain actions and upgrade hints without adapter metadata', () => {
    const html = render({
        modules: [host, { id: 'lamp', managed: true, enabled: true, version: '1.2',
            adapter: 'radio_id', adapter_version: 'radio_ver', installed: false }],
        catalog: [{ id: 'lamp', type: 'module', installed: true, upgrade_available: true, version: '2.0' }],
        packs: [{ id: 'lights', inject_adapter: 'radio_id', enabled: false }],
    });
    assert.match(html, /store.installed <span>2/);
    assert.match(html, /1\.2 → 2\.0/);
    assert.match(html, /storeUpgrade\('module','lamp'\)/);
    assert.match(html, /storeAct\('pack','lights',true\)/);
    assert.doesNotMatch(html, /zigbee|radio_id|radio_ver|store\.adapter|adapter:/);
});

test('available rows show plugin versions and installation without adapter details', () => {
    const html = render({ tab: 'avail', catalog: [
        { id: 'demo', type: 'module', version: '1.0', adapter: 'radio_id', adapter_version_expected: 'radio_ver' },
        { id: 'pack', type: 'pack', inject_adapter: 'radio_id', description: 'Preset' },
    ] });
    assert.match(html, /storeInstall\('module','demo'\)/);
    assert.match(html, /1\.0/);
    assert.match(html, /Preset/);
    assert.doesNotMatch(html, /radio_id|radio_ver|store\.adapter|adapter:/);
});

test('search filters merged plugin metadata without moving installed plugins to Available', () => {
    const data = {
        modules: [host, { id: 'local_only', managed: true }, { id: 'meter', managed: true }],
        catalog: [{ id: 'meter', type: 'module', description: 'Energy', installed: true }],
    };
    assert.match(render(data), /local_only/);
    assert.match(render({ ...data, query: 'energy' }), /storeUninstall\('module','meter'\)/);
    assert.match(render({ ...data, query: 'energy', tab: 'avail' }), /store.no_install_items/);
    assert.match(render({ ...data, query: 'zigbee' }), /store.no_installed_items/);
});
