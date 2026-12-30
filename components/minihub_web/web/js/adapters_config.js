/* Adapter switches for the Config page.
 *
 * Users only decide which adapters are on. The full adapters.json document is
 * fetched from GET /api/config/adapters and sent back unchanged on save, so
 * fields the console does not show (broker users, bound devices, Modbus maps,
 * plugin settings...) are never lost. PUT's `reload` flag applies changes now.
 */
const ADAPTER_CFG_ORDER = ['wifi', 'mqtt_broker', 'thread', 'matter', 'zigbee', 'ble_mesh', 'modbus'];

/* Wi-Fi and BLE Mesh coexist. On-chip Zigbee/Thread coexist with neither of
 * them, and on-chip Zigbee/Thread exclude each other. UART RCP Thread is not
 * on-chip (external_radio) and may run with Wi-Fi. See docs/en/radios.rst. */
const ADAPTER_RADIO_802154 = ['zigbee', 'thread'];
const ADAPTER_RADIO_WIFI_GROUP = ['wifi', 'ble_mesh'];

let adaptersCfg = null;
let adaptersCfgLoadedOnce = false;
let adaptersRuntime = {};
let adaptersSupport = {};
let adaptersExternalRadio = {};
let adaptersRcpUartPort = {};
/* Keys cleared from enabled→false on load because firmware lacks them. Draft
 * only until Save; warn reminds the operator to persist. */
let adaptersCfgClearedUnsupported = [];

function adaptersCfgHtml(s) {
    return String(s == null ? '' : s)
        .replace(/&/g, '&amp;').replace(/</g, '&lt;')
        .replace(/>/g, '&gt;').replace(/"/g, '&quot;');
}

function adaptersCfgJs(s) {
    return String(s == null ? '' : s)
        .replace(/\\/g, '\\\\').replace(/'/g, "\\'")
        .replace(/&/g, '&amp;').replace(/</g, '&lt;')
        .replace(/>/g, '&gt;').replace(/"/g, '&quot;');
}

function adaptersCfgLabel(key) {
    const k = 'sys.adapter.' + key;
    const s = t(k);
    return s === k ? key : s;
}

/* /api/adapters carries a `supported` boolean derived from the firmware's
 * Kconfig guards. Older firmwares lack it: leave those selectable. */
async function adaptersCfgLoadSupport() {
    try {
        const r = await fetch('/api/adapters');
        if (!r.ok) return false;
        const j = await r.json();
        if (!j || typeof j !== 'object' || Array.isArray(j)) return false;
        adaptersRuntime = j;
        adaptersSupport = {};
        adaptersExternalRadio = {};
        adaptersRcpUartPort = {};
        Object.keys(j).forEach(function (key) {
            const entry = j[key];
            if (entry && typeof entry === 'object') {
                if (Object.prototype.hasOwnProperty.call(entry, 'supported')) {
                    adaptersSupport[key] = !!entry.supported;
                }
                if (entry.external_radio === true) {
                    adaptersExternalRadio[key] = true;
                }
                if (typeof entry.rcp_uart_port === 'number') {
                    adaptersRcpUartPort[key] = entry.rcp_uart_port;
                }
            }
        });
        return true;
    } catch (e) {
        return false;
    }
}

function adaptersCfgIsOnSoc802154(key) {
    return ADAPTER_RADIO_802154.indexOf(key) >= 0 && !adaptersExternalRadio[key];
}

function adaptersCfgSharesRcpUart(a, b) {
    return a !== b &&
        ADAPTER_RADIO_802154.indexOf(a) >= 0 &&
        ADAPTER_RADIO_802154.indexOf(b) >= 0 &&
        adaptersExternalRadio[a] === true &&
        adaptersExternalRadio[b] === true &&
        typeof adaptersRcpUartPort[a] === 'number' &&
        adaptersRcpUartPort[a] === adaptersRcpUartPort[b];
}

function adaptersCfgEnabledKeys(cfg) {
    const source = cfg || adaptersCfg;
    const out = [];
    if (!source || !source.adapters || typeof source.adapters !== 'object') return out;
    Object.keys(source.adapters).forEach(function (key) {
        const slot = source.adapters[key];
        /* Mirrors firmware: only an explicit JSON false disables an adapter. */
        if (slot && typeof slot === 'object' && !Array.isArray(slot) && slot.enabled !== false) {
            out.push(key);
        }
    });
    return out;
}

function adaptersCfgToggleConflict(key, cfg) {
    const others = adaptersCfgEnabledKeys(cfg).filter(function (k) { return k !== key; });
    const is154 = adaptersCfgIsOnSoc802154(key);
    const isWifiGroup = ADAPTER_RADIO_WIFI_GROUP.indexOf(key) >= 0;
    const other154 = others.some(function (k) { return adaptersCfgIsOnSoc802154(k); });
    const otherGroup = others.some(function (k) { return ADAPTER_RADIO_WIFI_GROUP.indexOf(k) >= 0; });
    const sharedRcp = others.some(function (k) { return adaptersCfgSharesRcpUart(key, k); });
    if ((is154 && other154) || sharedRcp) return t('sys.adapters.conflict_with_154');
    if ((is154 && otherGroup) || (isWifiGroup && other154)) return t('sys.adapters.conflict_with_group');
    return null;
}

/* Defensive check before saving: a config from an older firmware (or another
 * client) could already contain an impossible combination. */
function adaptersCfgValidate(cfg) {
    const enabled = adaptersCfgEnabledKeys(cfg);
    const has154 = enabled.filter(function (k) { return adaptersCfgIsOnSoc802154(k); });
    const hasGroup = enabled.filter(function (k) { return ADAPTER_RADIO_WIFI_GROUP.indexOf(k) >= 0; });
    const sharedRcp = enabled.indexOf('zigbee') >= 0 &&
        enabled.indexOf('thread') >= 0 &&
        adaptersCfgSharesRcpUart('zigbee', 'thread');
    const problems = [];
    if (has154.length > 1 || sharedRcp) problems.push(t('sys.adapters_conflict_802154'));
    if (has154.length && hasGroup.length) problems.push(t('sys.adapters_conflict_group'));
    const unsupported = enabled.filter(function (k) { return adaptersSupport[k] === false; });
    if (unsupported.length) {
        problems.push(t('sys.adapters_unsupported_enabled', { names: unsupported.join(', ') }));
    }
    return problems;
}

function adaptersCfgShape(cfg) {
    if (!cfg || typeof cfg !== 'object' || Array.isArray(cfg)) {
        return { adapters: {} };
    }
    if (!cfg.adapters || typeof cfg.adapters !== 'object' || Array.isArray(cfg.adapters)) {
        cfg.adapters = {};
    }
    return cfg;
}

function adaptersCfgSlot(key) {
    if (!adaptersCfg) adaptersCfg = adaptersCfgShape(null);
    const slot = adaptersCfg.adapters[key];
    if (!slot || typeof slot !== 'object' || Array.isArray(slot)) {
        adaptersCfg.adapters[key] = {};
    }
    return adaptersCfg.adapters[key];
}

function adaptersCfgRowHtml(key) {
    const runtime = adaptersRuntime[key] || {};
    const version = runtime.adapter_version || runtime.module_version;
    const name = '<span class="adapter-name">' + adaptersCfgHtml(adaptersCfgLabel(key)) +
        (version ? '<small>' + adaptersCfgHtml(version) + '</small>' : '') + '</span>';
    /* Host RPC slots and plugin adapters may have no adapters.json entry.
     * Display their live state without inventing a switch or a config slot. */
    if (!Object.prototype.hasOwnProperty.call(adaptersCfg.adapters, key)) {
        const enabled = runtime === true || runtime.enabled === true;
        return '<div class="adapter-row readonly">' + name +
            '<span class="' + (enabled ? 'tag-on' : 'tag-off') + '">' +
            adaptersCfgHtml(t(enabled ? 'store.enabled' : 'store.disabled')) + '</span></div>';
    }
    const slot = adaptersCfg.adapters[key];
    const jsKey = adaptersCfgJs(key);
    const unsupported = adaptersSupport[key] === false;
    /* Firmware-missing adapters are never shown checked — load clears them in
     * the draft. Conflict rows that are still on stay clickable so they can
     * be turned off. */
    let on = slot && typeof slot === 'object' && !Array.isArray(slot) && slot.enabled !== false;
    if (unsupported) {
        on = false;
    }
    const conflict = adaptersCfgToggleConflict(key, adaptersCfg);
    const blocked = unsupported || (!on && !!conflict);
    const why = unsupported ? t('sys.adapters_unsupported') : conflict;
    return '<label class="adapter-row' + (blocked ? ' blocked' : '') +
        (unsupported ? ' unsupported' : '') + '">' +
        '<input type="checkbox" ' + (on ? 'checked' : '') + (blocked ? ' disabled' : '') +
        ' onchange="adaptersCfgSetEnabled(\'' + jsKey + '\',this.checked)" />' +
        name +
        (why ? '<span class="adapter-badge">' + adaptersCfgHtml(why) + '</span>' : '') +
        '</label>';
}

function adaptersCfgRender() {
    const host = document.getElementById('sys-adapters-list');
    if (!host || !adaptersCfg) return;
    if (window.mhIsTyping && window.mhIsTyping(host)) return;
    const keys = [...new Set([...Object.keys(adaptersCfg.adapters), ...Object.keys(adaptersRuntime)])];
    keys.sort(function (a, b) {
        const ia = ADAPTER_CFG_ORDER.indexOf(a);
        const ib = ADAPTER_CFG_ORDER.indexOf(b);
        if (ia < 0 && ib < 0) return a.localeCompare(b);
        if (ia < 0) return 1;
        if (ib < 0) return -1;
        return ia - ib;
    });
    if (!keys.length) {
        host.innerHTML = '<div class="sys-hint">' + adaptersCfgHtml(t('sys.adapters_empty')) + '</div>';
    } else {
        host.innerHTML = keys.map(adaptersCfgRowHtml).join('');
    }
    const warn = document.getElementById('sys-adapters-warn');
    if (warn) {
        const problems = adaptersCfgValidate(adaptersCfg);
        if (adaptersCfgClearedUnsupported.length) {
            problems.unshift(t('sys.adapters_unsupported_cleared', {
                names: adaptersCfgClearedUnsupported.join(', ')
            }));
        }
        warn.textContent = problems.join(' ');
        warn.hidden = problems.length === 0;
    }
}

/* Drop enabled flags the running firmware cannot honour so the UI never shows
 * a checked +「固件不支持」pair (adapters.json from another build often leaves
 * wifi/zigbee on). */
function adaptersCfgClearUnsupportedEnabled() {
    adaptersCfgClearedUnsupported = [];
    if (!adaptersCfg || !adaptersCfg.adapters) return;
    Object.keys(adaptersCfg.adapters).forEach(function (key) {
        if (adaptersSupport[key] !== false) return;
        const slot = adaptersCfg.adapters[key];
        if (!slot || typeof slot !== 'object' || Array.isArray(slot)) return;
        if (slot.enabled === false) return;
        slot.enabled = false;
        adaptersCfgClearedUnsupported.push(key);
    });
}

async function adaptersCfgLoad() {
    try {
        const r = await fetch('/api/config/adapters');
        if (!r.ok) {
            toast(t('sys.adapters_load_failed'));
            return false;
        }
        adaptersCfg = adaptersCfgShape(await r.json());
        await adaptersCfgLoadSupport();
        adaptersCfgClearUnsupportedEnabled();
        adaptersCfgLoadedOnce = true;
        adaptersCfgRender();
        return true;
    } catch (e) {
        toast(t('sys.network_error'));
        return false;
    }
}

function adaptersCfgSetEnabled(key, on) {
    /* Blocked rows are disabled in the form; keep this guard for stale events
     * so a click never opens a dialog. Draft state only - nothing is saved. */
    if (on && (adaptersSupport[key] === false || adaptersCfgToggleConflict(key, adaptersCfg))) {
        adaptersCfgRender();
        return;
    }
    /* Only touch `enabled` in the draft; every other field stays untouched. */
    adaptersCfgSlot(key).enabled = !!on;
    if (key === 'thread' && on && adaptersSupport.matter !== false) {
        adaptersCfgSlot('matter').enabled = true;
    }
    if (adaptersSupport[key] === false) {
        /* Keep cleared list in sync if the operator somehow flips state. */
        adaptersCfgClearedUnsupported = adaptersCfgClearedUnsupported.filter(function (k) {
            return k !== key;
        });
        if (!on) {
            adaptersCfgClearedUnsupported.push(key);
        }
    } else if (!on) {
        adaptersCfgClearedUnsupported = adaptersCfgClearedUnsupported.filter(function (k) {
            return k !== key;
        });
    }
    adaptersCfgRender();
}

async function adaptersCfgSave() {
    if (!adaptersCfg) {
        toast(t('sys.adapters_load_failed'));
        return false;
    }
    const problems = adaptersCfgValidate(adaptersCfg);
    if (problems.length) {
        toast(t('sys.adapters_conflict_save', { detail: problems.join(' ') }));
        return false;
    }
    const body = JSON.parse(JSON.stringify(adaptersCfg));
    /* One checkbox, one save button: changes always take effect immediately. */
    body.reload = true;
    try {
        const r = await fetch('/api/config/adapters', {
            method: 'PUT',
            headers: { 'Content-Type': 'application/json' },
            body: JSON.stringify(body)
        });
        if (!r.ok) {
            toast(mhHttpErrorText(r.status, await r.text()));
            return false;
        }
        adaptersCfgClearedUnsupported = [];
        toast(t('sys.adapters_saved'));
        if (typeof loadAdapters === 'function') loadAdapters();
        await adaptersCfgLoad();
        return true;
    } catch (e) {
        toast(t('sys.network_error'));
        return false;
    }
}
