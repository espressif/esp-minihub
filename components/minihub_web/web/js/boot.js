/* MiniHub web — startup */
window.mhWebBuild = '2026-12-25-01:03:09';
// Replaced by minify_web_assets.py from CONFIG_MINIHUB_WEB_VERSION (never edit by hand):
window.mhWebVersion = 'dev';

function toggleSecret(btn) {
    const field = btn && btn.closest ? btn.closest('.secret-field') : null;
    const input = field ? field.querySelector('input') : null;
    if (!input) return;
    const show = input.type === 'password';
    input.type = show ? 'text' : 'password';
    btn.textContent = show ? t('boot.hide') : t('boot.show');
    btn.setAttribute('aria-label', show ? t('boot.hide_password') : t('boot.show_password'));
}

/** Hub console session logout (top-right). Clears mh_sess so the LCD unlocks. */
async function hubLogout() {
    try {
        await fetch('/api/auth/logout', { method: 'POST', cache: 'no-store' });
    } catch (e) {
        /* still leave the console */
    }
    location.replace('/login?reason=logout&r=' + Date.now());
}

function syncHubLogoutBtn(status) {
    const btn = document.getElementById('hub-logout-btn');
    if (!btn) return;
    const show = !!(status && status.login_auth && status.logged_in);
    btn.hidden = !show;
}

(function installAuthFetchGuard() {
    const orig = window.fetch.bind(window);
    let redirecting = false;
    let checking = false;
    function shouldIgnore(url) {
        const u = String(url || '');
        return u.indexOf('/api/auth/login') >= 0 ||
            u.indexOf('/api/auth/setup') >= 0 ||
            u.indexOf('/api/auth/status') >= 0 ||
            u.indexOf('/api/auth/logout') >= 0 ||
            u.indexOf('/login') >= 0;
    }
    function isLoginPath(url) {
        try {
            const path = new URL(url, location.origin).pathname;
            return path === '/login' || path.indexOf('/login/') === 0;
        } catch (e) {
            return false;
        }
    }
    function goLogin() {
        if (redirecting) {
            return;
        }
        if (isLoginPath(location.href)) {
            return;
        }
        redirecting = true;
        /* Hop to /login?reason=expired; handle_login_page() clears only this
         * browser's mh_sess cookie (not the Hub RAM session — another console
         * may have taken it over). No client-side /api/auth/logout: its response
         * could be committed as the document. window.stop() is deliberately
         * absent: the browser drops these requests when the navigation commits.
         * A blank login page was the server appending a second response after
         * the 401; see api_auth() in minihub_web.c. */
        location.replace('/login?reason=expired&r=' + Date.now());
    }
    function responseNeedsLogin(r, url) {
        if (!r || shouldIgnore(url)) {
            return false;
        }
        if (r.status === 401) {
            return true;
        }

        if (r.redirected && isLoginPath(r.url)) {
            return true;
        }
        return false;
    }
    function sessionEnded(j) {
        return !!(j && j.login_auth && !j.logged_in);
    }
    function checkSession() {
        if (redirecting || checking || isLoginPath(location.href)) {
            return;
        }
        checking = true;
        orig('/api/auth/status', { cache: 'no-store' }).then(function (r) {
            if (r && r.status === 401) {
                goLogin();
                return null;
            }
            if (!r || !r.ok) {
                return null;
            }
            return r.json();
        }).then(function (j) {
            if (j) {
                syncHubLogoutBtn(j);
            }
            if (sessionEnded(j)) {
                goLogin();
            }
        }).catch(function () {}).then(function () {
            checking = false;
        });
    }
    window.fetch = function (input, init) {
        const url = (typeof input === 'string') ? input : (input && input.url);
        return orig(input, init).then(function (r) {
            if (responseNeedsLogin(r, url)) {
                goLogin();
            }
            return r;
        });
    };
    /* This endpoint sometimes takes seconds to answer on the Hub and holds an
     * httpd slot the whole time, pushing /api/points behind it. A dead session
     * already surfaces as a 401 on the next polled request (guard above) or as the
     * events socket closing, so this check only has to cover a console nobody is
     * touching. Focus and pageshow arrive in bursts; one check per interval is
     * plenty for those too. */
    const SESSION_CHECK_MS = 30000;
    const SESSION_CHECK_MIN_GAP_MS = 5000;
    let lastSessionCheckAt = 0;
    function checkSessionThrottled() {
        const now = Date.now();
        if (now - lastSessionCheckAt < SESSION_CHECK_MIN_GAP_MS) {
            return;
        }
        lastSessionCheckAt = now;
        checkSession();
    }
    checkSessionThrottled();
    setInterval(checkSessionThrottled, SESSION_CHECK_MS);
    document.addEventListener('visibilitychange', function () {
        if (!document.hidden) {
            checkSessionThrottled();
            /* Returning to a backgrounded tab: the poll/WS stream kept `pts`
             * current but skipped renderOverview while the tab was hidden, so the
             * overview DOM can be stale. Repaint it now (and refresh if the cache
             * is older than 2s). Guarded so it is a no-op before the UI boots. */
            if (typeof view !== 'undefined' && view === 'overview' && typeof renderOverview === 'function') {
                renderOverview();
                if (typeof pts !== 'undefined' && (!pts.length || (typeof lastPtsAt !== 'undefined' && Date.now() - lastPtsAt > 2000)) && typeof loadPoints === 'function') {
                    loadPoints();
                }
            }
        }
    });
    window.addEventListener('pageshow', checkSessionThrottled);
    window.addEventListener('focus', checkSessionThrottled);
})();

document.querySelectorAll('.nav-item').forEach(n => n.onclick = () => switchView(n.dataset.view));
document.getElementById('menu-btn').onclick = () => document.getElementById('sidebar').classList.toggle('open');

document.getElementById('user-row').onclick = async () => {
    const n = prompt(t('ov.name_prompt'), localName());
    if (!n || !n.trim()) return;
    try {
        await saveDisplayName(n.trim());
        renderLocalUser();
    } catch (e) {
        console.warn('display name save failed', e);
    }
};

document.querySelectorAll('#store-tabs .chip').forEach(c => {
    c.onclick = () => {
        storeTab = c.dataset.tab;
        renderStore();
    };
});
window.addEventListener('hashchange', applyLoginHash);
function applyFeatureFlags() {
    fetch('/api/').then(function (r) { return r.ok ? r.json() : null; }).then(function (info) {
        if (!info) return;
        window.minihubTailscale = !!info.tailscale_enabled;
        var tsCard = document.getElementById('sys-tailscale-card');
        if (tsCard) tsCard.hidden = !info.tailscale_enabled;
    }).catch(function () {});
}
applyFeatureFlags();
/* A failed first hop (hub reload, reboot) used to leave the stats at "-" until
 * the 30 s adapters tick. Retry the chain, and say so in the footer — the 1 s
 * loadPoints run overwrites that line as soon as the Hub answers again. */
function bootConsole() {
    loadAdapters().then(async (ok) => {
        if (!ok) {
            const foot = document.getElementById('foot');
            if (foot) foot.textContent = t('boot.reloading');
            setTimeout(bootConsole, 2000);
            return;
        }
        if (typeof ensureDwCatalog === 'function') {
            try { await ensureDwCatalog(); } catch (e) {}
        }
        await loadPoints();
        loadDisplayName();
        loadModulesForAuth().then(() => {
            loadMeta();
            applyLoginHash();
        });
        loadRtspCamStatusSafe();
        loadStoreData();
    });
}
/* Wait for the dictionary before the first render, otherwise the console paints in
 * one language and swaps a frame later. A rejected dictionary still boots: the
 * helper falls back to the key text and the page is already visible by then. */
/* WS up: poll every 1 s (self-rescheduling, so no request pile-up). */
const POINTS_POLL_WS_UP_MS = ONE_SECOND_MS;
const POINTS_POLL_WS_DOWN_MS = 3000;
/* Right after login the Hub often answers /api/points with an empty list — the
 * device rows simply have not been registered yet, and an empty list publishes no
 * event either. Keep asking briskly until the first devices land (and through the
 * same window at every console start). */
const POINTS_POLL_EMPTY_MS = 2000;
const POINTS_POLL_WARMUP_MS = 12000;
let eventsWsOpen = false;
let pointsPollTimer = null;
let consoleBootAt = Date.now();
function pointsPollPeriod() {
    if (!eventsWsOpen) return POINTS_POLL_WS_DOWN_MS;
    if (!pts.length) return POINTS_POLL_EMPTY_MS;
    if (Date.now() - consoleBootAt < POINTS_POLL_WARMUP_MS) return POINTS_POLL_WS_DOWN_MS;
    return POINTS_POLL_WS_UP_MS;
}
/* Self-rescheduling on purpose: a fixed interval would re-fire while the Hub is
 * still answering, which is exactly what piled sockets up in the first place. */
function schedulePointsPoll(delay) {
    if (pointsPollTimer) return;
    pointsPollTimer = setTimeout(async function () {
        pointsPollTimer = null;
        try {
            await loadPoints();
        } catch (e) {}
        schedulePointsPoll(pointsPollPeriod());
    }, typeof delay === 'number' ? delay : pointsPollPeriod());
}
function startConsolePolling() {
    consoleBootAt = Date.now();
    schedulePointsPoll();
    setInterval(loadRtspCamStatusSafe, 12000);
    setInterval(() => loadAdapters().then(async () => {
        await loadModulesForAuth();
        await loadMeta();
    }), 30000);
    setInterval(() => {
        if (!(adapterEnabled('zigbee') || adapterEnabled('ble_mesh'))) return;
        refreshRadioProv();
    }, 5000);
    connectEventsWs();
}

window.i18nReady.catch(function () {}).then(function () {
    /* The console document is only served to a live session. Start device
     * loads immediately; a 401 still hops to /login via the fetch guard. */
    bootConsole();
    startConsolePolling();
});
renderLocalUser();

function connectEventsWs() {
    let ws;
    let retryMs = 2000;
    let pointsTimer = null;
    let adaptersTimer = null;
    let storeTimer = null;
    function scheduleLoadPoints() {
        if (pointsTimer) {
            return;
        }
        pointsTimer = setTimeout(function () {
            pointsTimer = null;
            if (typeof loadPoints === 'function') {
                loadPoints();
            }
        }, 450);
    }
    function scheduleLoadAdapters() {
        if (adaptersTimer) {
            return;
        }
        adaptersTimer = setTimeout(function () {
            adaptersTimer = null;
            if (typeof loadAdapters === 'function') {
                loadAdapters();
            }
        }, 450);
    }
    function scheduleLoadStore() {
        if (storeTimer) {
            return;
        }
        storeTimer = setTimeout(function () {
            storeTimer = null;
            if (typeof loadStoreData === 'function') {
                loadStoreData();
            }
        }, 450);
    }
    function connect() {
        try {
            const proto = (location.protocol === 'https:') ? 'wss://' : 'ws://';
            ws = new WebSocket(proto + location.host + '/ws/events');
        } catch (e) {
            setTimeout(connect, retryMs);
            return;
        }
        ws.onopen = function () {
            retryMs = 2000;
            eventsWsOpen = true;
            /* Everything published while the socket was down never reached us. */
            scheduleLoadPoints();
        };
        ws.onmessage = function (ev) {
            try {
                const msg = JSON.parse(ev.data);
                if (!msg) return;
                /* hub.reloaded = a full reload finished, so the whole point set
                 * may have changed. Removals (uninstall/disable) publish no
                 * point.updated of their own, so this is the only signal.
                 * The store list needs it too: /api/modules serves REGISTERED
                 * modules, so an uninstalled one lingered there (and therefore
                 * in the "installed" tab) long after it was off disk. */
                if (msg.event_type === 'point.updated' || msg.event_type === 'hub.reloaded') {
                    scheduleLoadPoints();
                }
                if (msg.event_type === 'device_widgets.updated' || msg.event_type === 'hub.reloaded') {
                    scheduleLoadAdapters();
                }
                if (msg.event_type === 'hub.reloaded' || msg.event_type === 'store.module.installed') {
                    scheduleLoadStore();
                }
                if (msg.event_type === 'radio.permit_opened' || msg.event_type === 'radio.permit_closed') {
                    if (typeof refreshRadioProv === 'function') {
                        refreshRadioProv();
                    } else if (typeof loadPoints === 'function') {
                        scheduleLoadPoints();
                    }
                }
            } catch (e) {}
        };
        ws.onclose = function () {
            eventsWsOpen = false;
            setTimeout(connect, retryMs);
            if (retryMs < 15000) retryMs *= 1.5;
            /* The socket was carrying the fast updates; drop the long wait it
             * had queued and switch to the short period from here on. */
            if (pointsPollTimer) {
                clearTimeout(pointsPollTimer);
                pointsPollTimer = null;
            }
            schedulePointsPoll();
        };
        ws.onerror = function () {
            try { ws.close(); } catch (e) {}
        };
    }
    connect();
}


const UPDATE_HINT_DISMISS_KEY = 'mhUpdateHintDismiss';

function updateHintSignature(data) {
    /* LCD UI hints stay on the panel; Web banner only tracks firmware / web /
     * assets / plugins. */
    const fw = (data && data.firmware && data.firmware.version) ? String(data.firmware.version) : '';
    const web = (data && data.web && data.web.version) ? String(data.web.version) : '';
    const assets = (data && data.assets && data.assets.pending > 0) ? ('a' + String(data.assets.pending)) : '';
    const plugins = ((data && data.plugins) || []).map(function (p) {
        const id = (p && (p.id || p.name)) || '';
        return String(id) + '@' + String((p && p.version) || '');
    }).sort();
    return [fw, web, assets, plugins.join(',')].join('|');
}

function renderUpdateHint(data) {
    const el = document.getElementById('update-hint');
    const text = document.getElementById('update-hint-text');
    if (!el || !text) return;
    const parts = [];
    const fw = data && data.firmware;
    if (fw && fw.version) {
        parts.push(t('sys.hint_firmware', { version: fw.version }) +
            (fw.current ? t('sys.hint_installed', { version: fw.current }) : ''));
    }
    const plugins = (data && data.plugins) || [];
    plugins.forEach(function (p) {
        const name = (p && (p.name || p.id)) || t('sys.hint_plugin_default');
        const ver = (p && p.version) || '';
        parts.push(t('sys.hint_plugin', { name: name, version: ver }) +
            (p && p.installed ? t('sys.hint_installed', { version: p.installed }) : ''));
    });
    const web = data && data.web;
    if (web && web.version) {
        parts.push(t('sys.hint_web', { version: web.version }) +
            (web.current ? t('sys.hint_installed', { version: web.current }) : ''));
    }
    const assets = data && data.assets;
    if (assets && assets.pending > 0) {
        parts.push(t('sys.hint_assets', { n: assets.pending }));
    }
    if (!parts.length) {
        el.hidden = true;
        text.textContent = '';
        delete el.dataset.sig;
        return;
    }
    const sig = updateHintSignature(data);
    let dismissed = '';
    try { dismissed = localStorage.getItem(UPDATE_HINT_DISMISS_KEY) || ''; } catch (e) {}
    if (dismissed === sig) {
        el.hidden = true;
        text.textContent = '';
        delete el.dataset.sig;
        return;
    }
    text.textContent = parts.join(t('sys.hint_sep')) + t('sys.hint_sep') + t('sys.hint_manual');
    el.dataset.sig = sig;
    el.hidden = false;
}

function dismissUpdateHint() {
    const el = document.getElementById('update-hint');
    if (!el || !el.dataset.sig) return;
    try { localStorage.setItem(UPDATE_HINT_DISMISS_KEY, el.dataset.sig); } catch (e) {}
    el.hidden = true;
}

async function pollUpdateHint() {
    try {
        /* t() returns the raw key until /web/i18n/*.json lands, and this runs at
         * parse time (before i18n.js's fetch settles). Compose the banner only
         * after the dictionary is in, or it sticks as "sys.hint_web…" until the
         * next 60s tick (the i18n-pending reveal can beat the fetch). */
        if (window.i18nReady) {
            try { await window.i18nReady; } catch (e) {}
        }
        const r = await fetch('/api/update/hints');
        if (!r.ok) return;
        renderUpdateHint(await r.json());
    } catch (e) {}
}

const updateHintClose = document.getElementById('update-hint-x');
if (updateHintClose) updateHintClose.addEventListener('click', dismissUpdateHint);

pollUpdateHint();
setInterval(pollUpdateHint, 60000);
if (typeof loadTimezone === 'function') loadTimezone();

const PHONE_SYNC_SESSION_KEY = 'mh_sync_prompted_v1';
const PHONE_SYNC_TIME_DRIFT_MS = 10000;
const PHONE_SYNC_LOC_EPS = 0.01;
let pendingPhoneSync = null;

function formatBrowserUtcOffset() {
    const eastMin = -new Date().getTimezoneOffset();
    if (!Number.isFinite(eastMin) || eastMin < -12 * 60 || eastMin > 14 * 60 || (eastMin % 15) !== 0) {
        return '';
    }
    if (eastMin === 0) return 'UTC';
    const sign = eastMin > 0 ? '+' : '-';
    const absMin = Math.abs(eastMin);
    const h = Math.floor(absMin / 60);
    const m = absMin % 60;
    return m === 0 ? ('UTC' + sign + h) : ('UTC' + sign + h + ':' + String(m).padStart(2, '0'));
}

function formatLocalDateTime(ms) {
    const d = new Date(ms);
    const p = n => String(n).padStart(2, '0');
    return d.getFullYear() + '-' + p(d.getMonth() + 1) + '-' + p(d.getDate()) + ' ' +
        p(d.getHours()) + ':' + p(d.getMinutes()) + ':' + p(d.getSeconds());
}

const PORTAL_LOCATE_URL = 'https://minihub.espressif.com/locate/';

// minihub.espressif.com/locate/ is an HTTPS page that reads GPS coordinates on
// the visiting device, so only devices that may carry a GNSS receiver (phones
// and tablets) should be sent there. On the LAN HTTP origin
// navigator.geolocation is unavailable, so hardware cannot be probed directly;
// use mobile/tablet UA and touch points as a proxy and exclude plain desktops.
function mayHaveGps() {
    const ua = navigator.userAgent || '';
    if (/iPhone|iPod|iPad|Android|IEMobile|Windows Phone|BlackBerry|Opera Mini|Tablet/i.test(ua)) {
        return true;
    }
    // iPadOS 13+ reports a desktop Macintosh UA; touch points distinguish it.
    return navigator.platform === 'MacIntel' && navigator.maxTouchPoints > 1;
}

function localWebReturnUrl() {
    return location.origin + location.pathname + location.search;
}

// Only a confirmed 2xx response (readable via CORS) is treated as a usable
// portal. A 404, error status, timeout or CORS failure all return false, so the
// user is never navigated to a remote error page and always stays on the local
// web console.
async function probePortalLocate(timeoutMs) {
    if (!mayHaveGps() || navigator.onLine === false) return false;
    const ctrl = typeof AbortController === 'function' ? new AbortController() : null;
    const timer = setTimeout(() => { if (ctrl) ctrl.abort(); }, timeoutMs || 2000);
    try {
        const r = await fetch(PORTAL_LOCATE_URL, {
            method: 'GET',
            mode: 'cors',
            cache: 'no-store',
            signal: ctrl ? ctrl.signal : undefined
        });
        return !!r.ok;
    } catch (e) {
        return false;
    } finally {
        clearTimeout(timer);
    }
}

async function openPortalLocate() {
    if (!mayHaveGps()) return false;
    const ret = localWebReturnUrl();
    const rawLang = (typeof lang !== 'undefined' && lang) ? String(lang) : (navigator.language || 'zh');
    const qLang = rawLang.toLowerCase().startsWith('en') ? 'en' : 'zh';
    // Never leave the local web unless the portal is confirmed reachable.
    if (!await probePortalLocate(2000)) {
        if (typeof toast === 'function') toast(t('sync.portal_unreachable'), true);
        return false;
    }
    // If the navigation stalls after the probe, warn in-place instead of
    // leaving the user staring at a loading page. Cleared on pagehide when
    // the navigation actually commits.
    // Mark done before leaving so a 404 / Back navigation does not re-prompt.
    // consumePortalLocateHash() runs before the session-key check, so a
    // successful GPS handoff still saves coordinates on return.
    phoneSyncMarkDone();
    const slowTimer = setTimeout(() => {
        if (typeof toast === 'function') toast(t('sync.portal_unreachable'), true);
        location.replace(ret);
    }, 8000);
    window.addEventListener('pagehide', () => clearTimeout(slowTimer), { once: true });
    location.href = PORTAL_LOCATE_URL + '?return=' + encodeURIComponent(ret) + '&lang=' + qLang;
    return true;
}

async function consumePortalLocateHash() {
    const raw = (location.hash || '').replace(/^#/, '');
    if (!raw || !raw.includes('mh_loc=')) return false;
    const params = new URLSearchParams(raw);
    const locStr = params.get('mh_loc');
    try {
        history.replaceState(null, '', location.pathname + location.search);
    } catch (e) {}
    if (!locStr) return false;
    const parts = locStr.split(',');
    if (parts.length !== 2) return false;
    const lat = Number(parts[0]);
    const lon = Number(parts[1]);
    if (!Number.isFinite(lat) || !Number.isFinite(lon) ||
        lat < -90 || lat > 90 || lon < -180 || lon > 180) {
        return false;
    }
    try {
        const r = await fetch('/api/location', {
            method: 'POST',
            headers: { 'Content-Type': 'application/json' },
            body: JSON.stringify({ lat, lon, source: 'phone' })
        });
        if (r.ok) {
            if (typeof geoLoc !== 'undefined') geoLoc = null;
            phoneSyncMarkDone();
            if (typeof toast === 'function') toast(t('sync.gps_saved'));
            return true;
        }
    } catch (e) {}
    if (typeof toast === 'function') toast(t('sync.failed'), true);
    return false;
}

function collectBrowserLocation() {
    const gpsPromise = (window.isSecureContext && navigator.geolocation)
        ? new Promise(resolve => {
            navigator.geolocation.getCurrentPosition(
                pos => resolve({
                    lat: pos.coords.latitude,
                    lon: pos.coords.longitude,
                    via: 'gps',
                    source: 'phone'
                }),
                () => resolve(null),
                { enableHighAccuracy: true, timeout: 6000, maximumAge: 60000 }
            );
        })
        : Promise.resolve(null);

    return gpsPromise.then(async gps => {
        if (gps) return gps;
        try {
            await fetch('/api/location?refresh=1', { cache: 'no-store' });
            for (let i = 0; i < 8; i++) {
                const r = await fetch('/api/location', { cache: 'no-store' });
                if (r.ok) {
                    const d = await r.json();
                    if (d && d.ok && typeof d.lat === 'number' && typeof d.lon === 'number') {
                        return {
                            lat: d.lat,
                            lon: d.lon,
                            city: d.city || '',
                            region: d.region || '',
                            country: d.country || '',
                            via: 'ip',
                            source: 'phone'
                        };
                    }
                }
                await new Promise(resolve => setTimeout(resolve, 400));
            }
        } catch (e) {}
        return null;
    });
}

function phoneSyncMarkDone() {
    try { sessionStorage.setItem(PHONE_SYNC_SESSION_KEY, '1'); } catch (e) {}
}

function phoneSyncDismiss() {
    const modal = document.getElementById('phone-sync-modal');
    if (modal) modal.hidden = true;
    pendingPhoneSync = null;
    phoneSyncMarkDone();
}

async function phoneSyncConfirm() {
    if (!pendingPhoneSync) return phoneSyncDismiss();
    const state = pendingPhoneSync;
    const okBtn = document.getElementById('phone-sync-ok');
    if (okBtn) {
        okBtn.disabled = true;
        okBtn.textContent = t('sync.syncing');
    }
    try {
        const tasks = [];
        if (state.timeChanged || state.tzChanged) {
            const payload = {};
            if (state.timeChanged) payload.epoch_ms = Date.now();
            if (state.tzChanged && state.tz) payload.timezone = state.tz;
            tasks.push(fetch('/api/system/time', {
                method: 'POST',
                headers: { 'Content-Type': 'application/json' },
                body: JSON.stringify(payload)
            }));
        }
        if (!state.offerPortalGps && state.locChanged && state.loc) {
            const locPayload = {
                lat: state.loc.lat,
                lon: state.loc.lon,
                source: state.loc.source || 'phone'
            };
            if (state.loc.city) locPayload.city = state.loc.city;
            if (state.loc.region) locPayload.region = state.loc.region;
            if (state.loc.country) locPayload.country = state.loc.country;
            tasks.push(fetch('/api/location', {
                method: 'POST',
                headers: { 'Content-Type': 'application/json' },
                body: JSON.stringify(locPayload)
            }));
        }
        const results = tasks.length ? await Promise.all(tasks) : [];
        const allOk = results.every(r => r && r.ok);
        if (allOk) {
            if (typeof loadTimezone === 'function' && state.tzChanged) loadTimezone();
            if (typeof geoLoc !== 'undefined' && state.locChanged) geoLoc = null;
            if (state.offerPortalGps) {
                // openPortalLocate() probes first and only leaves the local web
                // on a 2xx; on 404/any failure it stays and dismisses.
                const left = await openPortalLocate();
                if (left) return;
                phoneSyncDismiss();
                return;
            }
            if (typeof toast === 'function') toast(t('sync.done'));
            phoneSyncDismiss();
        } else {
            if (typeof toast === 'function') toast(t('sync.failed'), true);
            if (okBtn) {
                okBtn.disabled = false;
                okBtn.textContent = t('sync.confirm');
            }
        }
    } catch (e) {
        if (typeof toast === 'function') toast(t('sync.failed'), true);
        if (okBtn) {
            okBtn.disabled = false;
            okBtn.textContent = t('sync.confirm');
        }
    }
}

async function maybePromptPhoneSync() {
    if (window.i18nReady) {
        try { await window.i18nReady; } catch (e) {}
    }

    const portalSaved = await consumePortalLocateHash();

    try {
        if (sessionStorage.getItem(PHONE_SYNC_SESSION_KEY) === '1') return;
    } catch (e) {}

    const tz = formatBrowserUtcOffset();
    const [loc, timeRes, locRes] = await Promise.all([
        portalSaved ? Promise.resolve(null) : collectBrowserLocation(),
        fetch('/api/system/time', { cache: 'no-store' }).then(r => r.ok ? r.json() : null).catch(() => null),
        fetch('/api/location', { cache: 'no-store' }).then(r => r.ok ? r.json() : null).catch(() => null)
    ]);

    const nowMs = Date.now();
    const timeChanged = !!(timeRes && timeRes.ok &&
        (!timeRes.synced || Math.abs(nowMs - Number(timeRes.epoch_ms || 0)) > PHONE_SYNC_TIME_DRIFT_MS));
    const tzChanged = !!(tz && timeRes && timeRes.ok && tz !== String(timeRes.timezone || ''));
    const locChanged = !!(loc && (!locRes || !locRes.ok ||
        Math.abs(loc.lat - Number(locRes.lat)) > PHONE_SYNC_LOC_EPS ||
        Math.abs(loc.lon - Number(locRes.lon)) > PHONE_SYNC_LOC_EPS));
    const hubHasPhoneLoc = !!(locRes && locRes.ok && (locRes.source === 'phone' || locRes.source === 'manual'));
    const offerPortalGps = mayHaveGps() && !window.isSecureContext && !portalSaved && !hubHasPhoneLoc;

    if (!timeChanged && !tzChanged && !locChanged && !offerPortalGps) {
        phoneSyncMarkDone();
        return;
    }

    const modal = document.getElementById('phone-sync-modal');
    const rowsEl = document.getElementById('phone-sync-rows');
    const okBtn = document.getElementById('phone-sync-ok');
    const gpsBtn = document.getElementById('phone-sync-gps-btn');
    if (!modal || !rowsEl) return;

    const rows = [];
    const safeEsc = typeof esc === 'function' ? esc : s => String(s);
    if (timeChanged) {
        rows.push('<div><b>' + safeEsc(t('sync.time')) + '：</b>' + safeEsc(formatLocalDateTime(nowMs)) + '</div>');
    }
    if (tzChanged) {
        rows.push('<div><b>' + safeEsc(t('sync.timezone')) + '：</b>' + safeEsc(tz) + '</div>');
    }
    if (offerPortalGps) {
        rows.push('<div><b>' + safeEsc(t('sync.location')) + '：</b>' + safeEsc(t('sync.source_gps')) + '</div>');
    } else if (locChanged && loc) {
        const srcLbl = loc.via === 'gps' ? t('sync.source_gps') : t('sync.source_ip');
        const place = [loc.city, loc.region].filter(Boolean).join(', ');
        const coord = loc.lat.toFixed(4) + ', ' + loc.lon.toFixed(4);
        const text = place ? (place + ' (' + coord + ') · ' + srcLbl) : (coord + ' · ' + srcLbl);
        rows.push('<div><b>' + safeEsc(t('sync.location')) + '：</b>' + safeEsc(text) + '</div>');
    }

    rowsEl.innerHTML = rows.join('');
    if (gpsBtn) {
        gpsBtn.hidden = true;
    }
    if (okBtn) {
        okBtn.hidden = false;
        okBtn.disabled = false;
        okBtn.textContent = t('sync.confirm');
    }
    pendingPhoneSync = { timeChanged, tzChanged, locChanged, offerPortalGps, tz, loc };
    modal.hidden = false;
}

maybePromptPhoneSync();

// Returning from the portal via Back (bfcache restore) does not rerun JS, so
// reset the confirm button that phoneSyncConfirm() disabled before jumping.
window.addEventListener('pageshow', () => {
    const okBtn = document.getElementById('phone-sync-ok');
    if (okBtn && typeof t === 'function') {
        okBtn.disabled = false;
        okBtn.textContent = t('sync.confirm');
    }
});
