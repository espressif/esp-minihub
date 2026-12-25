/* MiniHub Agent console: chat, LLM presets, IM channels, memory, skills, LCD shortcuts. */
(function () {
    window.agentTabName = 'chat';
    window.agentPollTimer = null;
    window.agentPending = {};   /* request_id -> user text */
    window.agentLog = [];       /* {role, text, phase} */
    window.agentCfg = null;
    window.agentRunsLoaded = false;
    window.agentImOpen = {};    /* platform -> boolean */
    window.agentMemState = {};  /* name -> { exists, editable, baseline, current } */
    window.agentShortcuts = []; /* [{ id, label, prompt }] */
    window.agentWechatQrTimer = null;
    window.agentWechatQrState = null;
})();

var AGENT_LLM_PRESETS = [
    { key: 'openai', label: 'OpenAI', host: 'api.openai.com', backend: 'openai_responses', baseUrl: 'https://api.openai.com/v1', model: 'gpt-5.6-sol', advanced: false },
    { key: 'bailian', label: '百炼 / Bailian', host: 'dashscope.aliyuncs.com', backend: 'openai_compatible', baseUrl: 'https://dashscope.aliyuncs.com/compatible-mode/v1', model: 'qwen3.6-plus', advanced: false },
    { key: 'deepseek', label: 'DeepSeek', host: 'api.deepseek.com', backend: 'openai_compatible', baseUrl: 'https://api.deepseek.com', model: 'deepseek-v4-pro', advanced: false },
    { key: 'anthropic', label: 'Anthropic', host: 'api.anthropic.com', backend: 'anthropic_compatible', baseUrl: 'https://api.anthropic.com/v1', model: 'claude-sonnet-4-6', advanced: false },
    { key: 'kimi_global', label: 'Kimi (Global)', host: 'api.moonshot.ai', backend: 'openai_compatible', baseUrl: 'https://api.moonshot.ai/v1', model: 'kimi-k2.6', advanced: false },
    { key: 'kimi_cn', label: 'Kimi (国内)', host: 'api.moonshot.cn', backend: 'openai_compatible', baseUrl: 'https://api.moonshot.cn/v1', model: 'kimi-k2.6', advanced: false },
    { key: 'minimax_global', label: 'MiniMax (Global)', host: 'api.minimax.io', backend: 'anthropic_compatible', baseUrl: 'https://api.minimax.io/anthropic/v1', model: 'MiniMax-M3', advanced: false },
    { key: 'minimax_cn', label: 'MiniMax (国内)', host: 'api.minimaxi.com', backend: 'anthropic_compatible', baseUrl: 'https://api.minimaxi.com/anthropic/v1', model: 'MiniMax-M3', advanced: false },
    { key: 'openai_compatible', label: 'OpenAI 兼容', host: '', backend: 'openai_compatible', baseUrl: 'https://api.openai.com/v1', model: 'gpt-4o-mini', advanced: true },
    { key: 'anthropic_compatible', label: 'Anthropic 兼容', host: '', backend: 'anthropic_compatible', baseUrl: 'https://api.anthropic.com/v1', model: 'claude-sonnet-4-6', advanced: true }
];

var AGENT_IM_PLATFORMS = [
    {
        key: 'telegram', i18n: 'ag.im_tg', fallback: 'Telegram',
        isConfigured: function (d) { return !!(d && (d.enabled || d.bot_token)); },
        fields: [
            { id: 'ag-cfg-tg-token', key: 'bot_token', label: 'Bot Token', type: 'password', ph: '123456:ABC...' },
            { id: 'ag-cfg-tg-chat', key: 'default_chat_id', label: 'Default Chat ID', type: 'text', ph: '' }
        ]
    },
    {
        key: 'feishu', i18n: 'ag.im_feishu', fallback: '飞书',
        isConfigured: function (d) { return !!(d && (d.enabled || d.app_id || d.app_secret)); },
        fields: [
            { id: 'ag-cfg-feishu-id', key: 'app_id', label: 'App ID', type: 'text', ph: 'cli_...' },
            { id: 'ag-cfg-feishu-secret', key: 'app_secret', label: 'App Secret', type: 'password', ph: '' },
            { id: 'ag-cfg-feishu-chat', key: 'default_chat_id', label: 'Default Chat ID', type: 'text', ph: '' }
        ]
    },
    {
        key: 'qq', i18n: 'ag.im_qq', fallback: 'QQ',
        isConfigured: function (d) { return !!(d && (d.enabled || d.app_id || d.app_secret)); },
        fields: [
            { id: 'ag-cfg-qq-id', key: 'app_id', label: 'App ID', type: 'text', ph: '' },
            { id: 'ag-cfg-qq-secret', key: 'app_secret', label: 'App Secret', type: 'password', ph: '' }
        ]
    },
    {
        key: 'wechat', i18n: 'ag.im_wechat', fallback: '微信',
        isConfigured: function (d) { return !!(d && (d.enabled || d.token || d.account_id)); },
        fields: [
            { id: 'ag-cfg-wechat-token', key: 'token', label: 'Token', type: 'password', ph: '' },
            { id: 'ag-cfg-wechat-account', key: 'account_id', label: 'Account ID', type: 'text', ph: '' },
            { id: 'ag-cfg-wechat-url', key: 'base_url', label: 'Base URL', type: 'text', ph: 'https://...' }
        ]
    }
];

var AGENT_MEMORY_META = {
    'memory.md': { i18n: 'ag.memory_long_term', fallback: '长期记忆' },
    'soul.md': { i18n: 'ag.memory_soul', fallback: '人格设定 (Soul)' },
    'identity.md': { i18n: 'ag.memory_identity', fallback: '身份档案 (Identity)' },
    'user.md': { i18n: 'ag.memory_user', fallback: '用户信息 (User)' }
};

function agentT(key, fallback) {
    return window.t ? t(key) : fallback;
}

function agentTab(name) {
    window.agentTabName = name;
    document.querySelectorAll('#ag-tabs .chip').forEach(function (c) {
        c.classList.toggle('on', c.dataset.agTab === name);
    });
    ['chat', 'llm', 'im', 'memory', 'skills', 'shortcuts'].forEach(function (n) {
        const el = document.getElementById('ag-pane-' + n);
        if (el) el.hidden = (n !== name);
    });
    if (name === 'skills') agentLoadSkills();
    if (name === 'llm' || name === 'im' || name === 'shortcuts') agentLoadConfig();
    if (name === 'memory') agentLoadMemory();
}

function agentInit() {
    agentRenderLlmPresets();
    agentLoadStatus();
    agentLoadConfig();
    agentLoadSkills();
    agentLoadRuns();
    agentRenderLog();
    if (!window.agentPollTimer) {
        window.agentPollTimer = setInterval(function () {
            if (view !== 'agent') {
                clearInterval(window.agentPollTimer);
                window.agentPollTimer = null;
                return;
            }
            agentLoadStatus();
            agentPollRuns();
        }, 1000);
    }
}

/* ── Status & Chat ───────────────────────────────────────────────────── */

function agentLoadStatus() {
    return fetch('/api/v1/agent/status').then(function (r) { return r.json(); }).then(function (d) {
        const el = document.getElementById('ag-status');
        if (!el) return;
        let phase = d.phase || 'idle';
        if (phase === 'thinking') phase = agentT('ag.phase_thinking', 'Thinking');
        else if (phase === 'calling_tool') phase = agentT('ag.phase_tool', 'Calling tool') + (d.last_tool ? ' ' + d.last_tool : '');
        else if (phase === 'error') phase = 'Error';
        else phase = agentT('ag.phase_idle', 'Idle');
        el.textContent = phase + (d.llm_configured ? '' : ' (LLM not configured)');
        const btn = document.getElementById('ag-send-btn');
        if (btn) btn.disabled = !d.llm_configured || (d.active_request_id > 0);
    }).catch(function () {});
}

function agentLoadRuns() {
    if (window.agentRunsLoaded) return;
    window.agentRunsLoaded = true;
    fetch('/api/v1/agent/runs').then(function (r) { return r.json(); }).then(function (list) {
        if (!Array.isArray(list) || !list.length) return;
        list.forEach(function (run) {
            if (run.user_text) {
                window.agentLog.push({ role: 'user', text: run.user_text });
            }
            window.agentLog.push({ role: 'assistant', text: run.reply || run.error || '(empty)' });
        });
        agentRenderLog();
    }).catch(function () {});
}

function agentPollRuns() {
    const ids = Object.keys(window.agentPending);
    if (!ids.length) return;
    ids.forEach(function (id) {
        fetch('/api/v1/agent/runs/' + encodeURIComponent(id)).then(function (r) { return r.json(); }).then(function (d) {
            if (d && (d.status === 'done' || d.status === 'error')) {
                delete window.agentPending[id];
                window.agentLog.push({ role: 'assistant', text: d.reply || d.error || '(empty)' });
                agentRenderLog();
            }
        }).catch(function () {});
    });
}

function agentRenderLog() {
    const box = document.getElementById('ag-chat-log');
    if (!box) return;
    if (!window.agentLog.length) {
        box.innerHTML = '<div style="color:var(--dim);font-size:.85rem">' +
            esc(agentT('ag.empty', 'Enter a prompt to talk to the MiniHub agent.')) + '</div>';
        return;
    }
    box.innerHTML = window.agentLog.slice(-60).map(function (m) {
        const who = m.role === 'user'
            ? agentT('ag.role_user', 'User: ')
            : agentT('ag.role_assistant', 'Assistant: ');
        const bg = m.role === 'user' ? 'rgba(59,130,246,.12)' : 'rgba(148,163,184,.12)';
        return '<div style="align-self:' + (m.role === 'user' ? 'flex-end' : 'flex-start') +
            ';max-width:85%;padding:8px 10px;border-radius:8px;background:' + bg +
            ';white-space:pre-wrap"><b>' + who + '</b>' + esc(m.text) + '</div>';
    }).join('');
    box.scrollTop = box.scrollHeight;
}

function agentChatSend() {
    const input = document.getElementById('ag-chat-input');
    const text = ((input && input.value) || '').trim();
    if (!text) return;
    fetch('/api/v1/agent/chat', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ session_id: 'web_default', message: text })
    }).then(function (r) { return r.json().then(function (d) { return { ok: r.ok, status: r.status, d: d }; }); })
      .then(function (x) {
          if (!x.ok) { toast(x.d && x.d.error ? x.d.error : 'chat failed'); return; }
          window.agentPending[String(x.d.request_id)] = text;
          window.agentLog.push({ role: 'user', text: text });
          agentRenderLog();
          if (input) input.value = '';
          agentPollRuns();
          agentLoadStatus();
      }).catch(function (e) { toast(String(e)); });
}

function agentChatClear() {
    window.agentLog = [];
    window.agentPending = {};
    agentRenderLog();
}

/* ── Skills ──────────────────────────────────────────────────────────── */

function agentLoadSkills() {
    const box = document.getElementById('ag-skill-list');
    if (!box) return;
    fetch('/api/v1/agent/skills').then(function (r) { return r.json(); }).then(function (d) {
        if (!Array.isArray(d)) { box.textContent = '[]'; return; }
        if (!d.length) {
            box.innerHTML = '<div style="color:var(--dim)">' + esc(agentT('ag.skills_empty', 'No skills yet.')) + '</div>';
            return;
        }
        box.innerHTML = d.map(function (s) {
            const groups = (s.cap_groups || []).join(', ');
            return '<div style="display:flex;align-items:center;gap:8px;padding:8px 0;border-bottom:1px solid var(--border)">' +
                '<div style="flex:1"><b>' + esc(s.id) + '</b>' +
                (s.summary ? '<div style="font-size:.8rem;color:var(--dim)">' + esc(s.summary) + '</div>' : '') +
                (groups ? '<div style="font-size:.75rem;color:var(--dim)">cap_groups: ' + esc(groups) + '</div>' : '') +
                '</div><span style="font-size:.75rem;color:var(--dim)">' + esc(s.manage_mode || '') + '</span>' +
                (s.manage_mode === 'runtime' ? '<button class="btn-sm" type="button" onclick="agentSkillEdit(\'' +
                    esc(s.id).replace(/'/g, "\\'") + '\')">' + esc(agentT('ag.edit', 'Edit')) + '</button>' +
                    '<button class="btn-sm" type="button" onclick="agentSkillDelete(\'' +
                    esc(s.id).replace(/'/g, "\\'") + '\')">' + esc(agentT('ag.delete', 'Delete')) + '</button>' : '') +
                '</div>';
        }).join('');
    }).catch(function () {});
}

function agentSkillEdit(id) {
    const content = prompt(agentT('ag.skill_content', 'SKILL.md content (frontmatter with name/description):'),
        '---\n{\n  "name": "' + (id || 'my_skill') + '",\n  "description": "Describe when to use this skill.",\n  "metadata": { "cap_groups": ["minihub_devices"] }\n}\n---\n\n# ' + (id || 'my_skill') + '\n');
    if (content === null || !content.trim()) return;
    const skillId = id || prompt(agentT('ag.skill_id', 'Skill id (letters, digits, _ or -):'), 'my_skill');
    if (!skillId) return;
    fetch('/api/v1/agent/skills', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ id: skillId.trim(), content: content })
    }).then(function (r) { return r.json().then(function (d) { return { ok: r.ok, d: d }; }); })
      .then(function (x) {
          if (!x.ok) toast(x.d && x.d.error ? x.d.error : 'skill save failed');
          else { toast('OK'); agentLoadSkills(); }
      }).catch(function (e) { toast(String(e)); });
}

function agentSkillDelete(id) {
    if (!confirm(agentT('ag.skill_del_confirm', 'Delete skill?') + ' ' + id)) return;
    fetch('/api/v1/agent/skills/' + encodeURIComponent(id), { method: 'DELETE' })
        .then(function (r) { return r.json().then(function (d) { return { ok: r.ok, d: d }; }); })
        .then(function (x) {
            if (!x.ok) toast(x.d && x.d.error ? x.d.error : 'delete failed');
            else { toast('OK'); agentLoadSkills(); }
        }).catch(function (e) { toast(String(e)); });
}

/* ── Config Load + LLM / IM / Shortcuts ──────────────────────────────── */

function agentSetVal(id, val) {
    const el = document.getElementById(id);
    if (el) el.value = (val == null) ? '' : val;
}

function agentRenderLlmPresets(activeKey) {
    const box = document.getElementById('ag-llm-presets');
    if (!box) return;
    box.innerHTML = AGENT_LLM_PRESETS.map(function (p) {
        const on = activeKey === p.key;
        return '<button class="chip' + (on ? ' on' : '') +
            '" type="button" data-preset="' + esc(p.key) + '" onclick="agentApplyLlmPreset(\'' +
            esc(p.key) + '\')">' + (on ? '&#10003; ' : '') + esc(p.label) + '</button>';
    }).join('');
}

function agentDetectLlmPreset(llm) {
    if (!llm) return '';
    const url = (llm.base_url || '').trim().toLowerCase().replace(/\/+$/, '');
    const bt = (llm.backend_type || '').trim();
    for (let i = 0; i < AGENT_LLM_PRESETS.length; i++) {
        const p = AGENT_LLM_PRESETS[i];
        if (!p.advanced && p.host && url.indexOf(p.host) !== -1) {
            return p.key;
        }
    }
    if (bt === 'anthropic_compatible') return 'anthropic_compatible';
    if (bt === 'openai_compatible' || bt === 'openai_responses') return 'openai_compatible';
    return '';
}

function agentRenderLlmCurrent(selectedKey) {
    const box = document.getElementById('ag-llm-current');
    if (!box) return;
    const saved = window.agentCfg && window.agentCfg.llm;
    const savedKey = agentDetectLlmPreset(saved);
    const v = function (id) { const e = document.getElementById(id); return e ? e.value.trim() : ''; };
    const curKey = selectedKey != null ? selectedKey : agentDetectLlmPreset({
        backend_type: v('ag-cfg-backend'),
        base_url: v('ag-cfg-baseurl')
    });
    const isSavedProvider = !!(saved && curKey === savedKey);
    const p = AGENT_LLM_PRESETS.find(function (x) { return x.key === curKey; });
    const label = p ? p.label : (v('ag-cfg-backend') || '--');
    const model = isSavedProvider ? ((saved && saved.model) || '--') : (v('ag-cfg-model') || '--');
    const configured = isSavedProvider && !!(saved && saved.configured);
    const badge = configured
        ? '<span class="ag-badge ok">' + esc(agentT('ag.im_configured', 'Configured')) + '</span>'
        : '<span class="ag-badge off">' + esc(agentT('ag.im_unconfigured', 'Not configured')) + '</span>';
    const dirtyBadge = window.agentLlmEdited
        ? '<span class="ag-badge off">' + esc(agentT('ag.unsaved', 'Unsaved changes')) + '</span>'
        : '';
    box.innerHTML = '<span>' + esc(agentT('ag.llm_current', 'Active')) + ':</span>' +
        '<b>' + esc(label) + '</b>' +
        '<span class="ag-cur-model">' + esc(model) + '</span>' + badge + dirtyBadge;
}

function agentMarkLlmEdited() {
    window.agentLlmEdited = true;
    const v = function (id) { const e = document.getElementById(id); return e ? e.value : ''; };
    const key = agentDetectLlmPreset({
        backend_type: v('ag-cfg-backend'),
        base_url: v('ag-cfg-baseurl')
    });
    agentRenderLlmPresets(key);
    agentRenderLlmCurrent(key);
}

function agentApplyLlmPreset(key) {
    const p = AGENT_LLM_PRESETS.find(function (x) { return x.key === key; });
    if (!p) return;
    const saved = window.agentCfg && window.agentCfg.llm;
    const savedKey = agentDetectLlmPreset(saved);
    window.agentLlmEdited = false;
    if (saved && key === savedKey) {
        agentSetVal('ag-cfg-backend', saved.backend_type || p.backend);
        agentSetVal('ag-cfg-baseurl', saved.base_url || p.baseUrl);
        agentSetVal('ag-cfg-model', saved.model || p.model);
        agentSetVal('ag-cfg-apikey', saved.api_key || '');
    } else {
        agentSetVal('ag-cfg-backend', p.backend);
        agentSetVal('ag-cfg-baseurl', p.baseUrl);
        agentSetVal('ag-cfg-model', p.model);
        agentSetVal('ag-cfg-apikey', '');
    }
    agentRenderLlmPresets(p.key);
    agentRenderLlmCurrent(p.key);
    const adv = document.getElementById('ag-llm-adv');
    if (adv) adv.open = !!p.advanced;
}

function agentLoadConfig() {
    fetch('/api/v1/agent/config').then(function (r) { return r.json(); }).then(function (c) {
        if (!c || !c.llm) return;
        window.agentCfg = c;
        window.agentLlmEdited = false;
        agentSetVal('ag-cfg-backend', c.llm.backend_type || 'openai_compatible');
        agentSetVal('ag-cfg-baseurl', c.llm.base_url);
        agentSetVal('ag-cfg-model', c.llm.model);
        agentSetVal('ag-cfg-apikey', c.llm.api_key || '');
        agentSetVal('ag-cfg-timeout', c.llm.timeout_ms);
        agentSetVal('ag-cfg-maxtokens', c.llm.max_tokens);
        const savedKey = agentDetectLlmPreset(c.llm);
        agentRenderLlmPresets(savedKey);
        agentRenderLlmCurrent(savedKey);
        agentRenderImList(c.im || {});
        window.agentShortcuts = Array.isArray(c.lcd_shortcuts) ? c.lcd_shortcuts.map(function (s) {
            return { id: s.id || '', label: s.label || '', prompt: s.prompt || '' };
        }) : [];
        agentRenderShortcuts();
    }).catch(function () {});
}

function agentPutConfig(body) {
    return fetch('/api/v1/agent/config', {
        method: 'PUT',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify(body)
    }).then(function (r) { return r.json().then(function (d) { return { ok: r.ok, d: d }; }); })
      .then(function (x) {
          if (!x.ok) toast(x.d && x.d.error ? x.d.error : 'config save failed');
          else { toast('OK'); agentLoadConfig(); agentLoadStatus(); }
      }).catch(function (e) { toast(String(e)); });
}

function agentSaveLlm() {
    const v = function (id) { const e = document.getElementById(id); return e ? e.value : ''; };
    agentPutConfig({
        llm: {
            backend_type: v('ag-cfg-backend'),
            base_url: v('ag-cfg-baseurl').trim(),
            model: v('ag-cfg-model').trim(),
            api_key: v('ag-cfg-apikey').trim(),
            timeout_ms: Number(v('ag-cfg-timeout')) || 30000,
            max_tokens: Number(v('ag-cfg-maxtokens')) || 1024
        }
    });
}

/* ── IM Channels ─────────────────────────────────────────────────────── */

function agentRenderImList(im) {
    const box = document.getElementById('ag-im-list');
    if (!box) return;
    box.innerHTML = AGENT_IM_PLATFORMS.map(function (p) {
        const data = im[p.key] || {};
        const configured = p.isConfigured(data);
        const open = !!window.agentImOpen[p.key];
        const badge = configured
            ? '<span class="ag-badge ok">' + esc(agentT('ag.im_configured', 'Configured')) + '</span>'
            : '<span class="ag-badge off">' + esc(agentT('ag.im_unconfigured', 'Not configured')) + '</span>';
        const clearBtn = configured
            ? '<button class="btn-sm" type="button" onclick="event.stopPropagation();agentClearIm(\'' + p.key + '\')">' +
              esc(agentT('ag.im_clear', 'Clear')) + '</button>'
            : '';
        const fieldsHtml = p.fields.map(function (f) {
            return '<div class="ag-field"><label>' + esc(f.label) + '</label>' +
                '<input class="store-search" id="' + f.id + '" type="' + f.type + '" autocomplete="off" placeholder="' +
                esc(f.ph) + '" value="' + esc(data[f.key] || '') + '" /></div>';
        }).join('');
        const qrHtml = (p.key === 'wechat')
            ? '<div class="ag-qr-panel">' +
                  '<div class="ag-qr-bar">' +
                      '<span class="ag-qr-status" id="ag-wx-qr-status">' + esc(agentT('ag.wechat_qr_idle', 'Click Generate QR and scan with WeChat.')) + '</span>' +
                      '<span style="display:flex;gap:6px">' +
                          '<button class="btn-sm on" type="button" onclick="agentWechatQrStart()">' + esc(agentT('ag.wechat_qr_gen', 'Generate QR')) + '</button>' +
                          '<button class="btn-sm" type="button" id="ag-wx-qr-cancel" onclick="agentWechatQrCancel()" disabled>' + esc(agentT('ag.wechat_qr_cancel', 'Cancel')) + '</button>' +
                      '</span>' +
                  '</div>' +
                  '<div class="ag-qr-box" id="ag-wx-qr-box" hidden>' +
                      '<div class="ag-qr-img" id="ag-wx-qr-img"></div>' +
                      '<a class="ag-qr-link" id="ag-wx-qr-link" target="_blank" rel="noopener noreferrer">' + esc(agentT('ag.wechat_qr_open', 'Open login link')) + '</a>' +
                  '</div>' +
              '</div>'
            : '';
        return '<div class="ag-im-row' + (open ? ' open' : '') + '">' +
            '<div class="ag-im-head" onclick="agentToggleIm(\'' + p.key + '\')">' +
                '<span class="ag-im-name">' + esc(agentT(p.i18n, p.fallback)) + '</span>' +
                badge +
                '<span style="margin-left:auto;display:flex;align-items:center;gap:8px">' +
                    clearBtn + '<span class="ag-im-chev">&#9656;</span>' +
                '</span>' +
            '</div>' +
            '<div class="ag-im-body"' + (open ? '' : ' hidden') + '>' +
                '<label class="ag-toggle-row"><span>' + esc(agentT('ag.im_enabled', 'Enable channel')) + '</span>' +
                    '<input type="checkbox" id="ag-cfg-' + p.key + '-en"' + (data.enabled ? ' checked' : '') + ' />' +
                '</label>' +
                qrHtml +
                '<div class="ag-grid2">' + fieldsHtml + '</div>' +
            '</div>' +
        '</div>';
    }).join('');
    if (window.agentWechatQrState && window.agentImOpen.wechat) {
        agentWechatQrRender(window.agentWechatQrState);
    }
}

function agentWechatQrStopPoll() {
    if (window.agentWechatQrTimer) {
        clearTimeout(window.agentWechatQrTimer);
        window.agentWechatQrTimer = null;
    }
}

function agentWechatQrRender(st) {
    window.agentWechatQrState = st;
    const statusEl = document.getElementById('ag-wx-qr-status');
    const boxEl = document.getElementById('ag-wx-qr-box');
    const imgEl = document.getElementById('ag-wx-qr-img');
    const linkEl = document.getElementById('ag-wx-qr-link');
    const cancelEl = document.getElementById('ag-wx-qr-cancel');
    if (!statusEl) return;
    const msg = (st && (st.message || st.status)) || agentT('ag.wechat_qr_idle', 'Click Generate QR and scan with WeChat.');
    statusEl.textContent = msg;
    if (cancelEl) cancelEl.disabled = !(st && st.active);
    const url = (st && st.qr_data_url) || '';
    if (boxEl && imgEl && linkEl) {
        if (url) {
            boxEl.hidden = false;
            linkEl.href = url;
            if (typeof qrcode === 'function') {
                try {
                    const qr = qrcode(0, 'M');
                    qr.addData(url);
                    qr.make();
                    imgEl.innerHTML = qr.createImgTag(4, 8);
                } catch (e) {
                    imgEl.textContent = url;
                }
            } else {
                imgEl.textContent = url;
            }
        } else {
            boxEl.hidden = true;
            imgEl.innerHTML = '';
        }
    }
}

function agentWechatQrStart() {
    agentWechatQrStopPoll();
    fetch('/api/v1/agent/im/wechat/login/start', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ force: true })
    }).then(function (r) { return r.json().then(function (d) { return { ok: r.ok, d: d }; }); })
      .then(function (x) {
          if (!x.ok || (x.d && x.d.ok === false)) {
              toast((x.d && x.d.error) || 'WeChat QR start failed');
              return;
          }
          agentWechatQrRender(x.d);
          window.agentWechatQrTimer = setTimeout(agentWechatQrPoll, 1200);
      }).catch(function (e) { toast(String(e)); });
}

function agentWechatQrPoll() {
    fetch('/api/v1/agent/im/wechat/login/status').then(function (r) { return r.json(); }).then(function (d) {
        if (!d || d.ok === false) {
            agentWechatQrStopPoll();
            return;
        }
        agentWechatQrRender(d);
        if (d.completed) {
            if (d.persisted || d.configured) {
                agentWechatQrStopPoll();
                const en = document.getElementById('ag-cfg-wechat-en');
                if (en) en.checked = true;
                agentSetVal('ag-cfg-wechat-account', d.account_id || '');
                agentSetVal('ag-cfg-wechat-url', d.base_url || 'https://ilinkai.weixin.qq.com');
                toast('OK');
                agentLoadConfig();
                return;
            }
            window.agentWechatQrTimer = setTimeout(agentWechatQrPoll, 1500);
            return;
        }
        if (d.active) {
            window.agentWechatQrTimer = setTimeout(agentWechatQrPoll, 1500);
        }
    }).catch(function () { agentWechatQrStopPoll(); });
}

function agentWechatQrCancel() {
    agentWechatQrStopPoll();
    fetch('/api/v1/agent/im/wechat/login/cancel', { method: 'POST' })
        .then(function (r) { return r.json(); })
        .then(function () { agentWechatQrRender({ active: false, status: 'cancelled', message: agentT('ag.wechat_qr_idle', '') }); })
        .catch(function (e) { toast(String(e)); });
}

function agentToggleIm(key) {
    window.agentImOpen[key] = !window.agentImOpen[key];
    agentRenderImList((window.agentCfg && window.agentCfg.im) || {});
}

function agentClearIm(key) {
    if (!confirm(agentT('ag.im_clear_confirm', 'Clear IM configuration for this platform?'))) return;
    const im = {};
    im[key] = { clear: true };
    agentPutConfig({ im: im });
}

function agentSaveIm() {
    const v = function (id) { const e = document.getElementById(id); return e ? e.value.trim() : ''; };
    const ck = function (id) { const e = document.getElementById(id); return !!(e && e.checked); };
    const im = {};
    AGENT_IM_PLATFORMS.forEach(function (p) {
        const obj = { enabled: ck('ag-cfg-' + p.key + '-en') };
        p.fields.forEach(function (f) { obj[f.key] = v(f.id); });
        im[p.key] = obj;
    });
    agentPutConfig({ im: im });
}

/* ── Memory ──────────────────────────────────────────────────────────── */

function agentLoadMemory() {
    const box = document.getElementById('ag-memory-list');
    if (!box) return;
    fetch('/api/v1/agent/memory').then(function (r) { return r.json(); }).then(function (d) {
        const files = (d && Array.isArray(d.files)) ? d.files : [];
        files.forEach(function (f) {
            window.agentMemState[f.name] = {
                exists: !!f.exists,
                editable: !!f.editable,
                baseline: f.content || '',
                current: f.content || ''
            };
        });
        agentRenderMemory(files.map(function (f) { return f.name; }));
    }).catch(function (e) { toast(String(e)); });
}

function agentRenderMemory(names) {
    const box = document.getElementById('ag-memory-list');
    if (!box) return;
    const list = names || Object.keys(AGENT_MEMORY_META);
    box.innerHTML = list.map(function (name) {
        const st = window.agentMemState[name] || { exists: false, editable: name !== 'memory.md', baseline: '', current: '' };
        const meta = AGENT_MEMORY_META[name] || { i18n: '', fallback: name };
        const title = meta.i18n ? agentT(meta.i18n, meta.fallback) : meta.fallback;
        const dirty = st.current !== st.baseline;
        const body = (!st.exists && !st.editable)
            ? '<div class="ag-mem-empty">' + esc(agentT('ag.memory_missing', 'Long-term memory has not been generated yet.')) + '</div>'
            : '<textarea class="ag-mem-ta" id="ag-mem-ta-' + esc(name) + '"' + (st.editable ? '' : ' readonly') +
              ' oninput="agentMemoryInput(\'' + esc(name) + '\', this.value)">' + esc(st.current) + '</textarea>';
        const foot = st.editable
            ? '<div class="ag-mem-foot">' +
                  '<button class="btn-sm" type="button" id="ag-mem-dis-' + esc(name) + '"' + (dirty ? '' : ' disabled') +
                      ' onclick="agentMemoryDiscard(\'' + esc(name) + '\')">' + esc(agentT('ag.memory_discard', 'Discard')) + '</button>' +
                  '<button class="btn-sm on" type="button" id="ag-mem-sav-' + esc(name) + '"' + (dirty ? '' : ' disabled') +
                      ' onclick="agentMemorySave(\'' + esc(name) + '\')">' + esc(agentT('ag.memory_save', 'Save')) + '</button>' +
              '</div>'
            : '';
        return '<div class="card ag-mem-card">' +
            '<div class="ag-mem-head">' +
                '<span class="ag-mem-title">' + esc(title) + '</span>' +
                '<span class="ag-mem-path">/memory/' + esc(name) + '</span>' +
                (st.editable ? '' : '<span class="ag-badge off">' + esc(agentT('ag.memory_readonly', 'Read-only')) + '</span>') +
            '</div>' +
            body + foot +
        '</div>';
    }).join('');
}

function agentMemoryInput(name, val) {
    if (!window.agentMemState[name]) return;
    window.agentMemState[name].current = val;
    const dirty = val !== window.agentMemState[name].baseline;
    const sav = document.getElementById('ag-mem-sav-' + name);
    const dis = document.getElementById('ag-mem-dis-' + name);
    if (sav) sav.disabled = !dirty;
    if (dis) dis.disabled = !dirty;
}

function agentMemoryDiscard(name) {
    const st = window.agentMemState[name];
    if (!st) return;
    st.current = st.baseline;
    const ta = document.getElementById('ag-mem-ta-' + name);
    if (ta) ta.value = st.baseline;
    agentMemoryInput(name, st.baseline);
}

function agentMemorySave(name) {
    const st = window.agentMemState[name];
    if (!st || !st.editable) return;
    fetch('/api/v1/agent/memory', {
        method: 'PUT',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ name: name, content: st.current })
    }).then(function (r) { return r.json().then(function (d) { return { ok: r.ok, d: d }; }); })
      .then(function (x) {
          if (!x.ok) { toast(x.d && x.d.error ? x.d.error : 'memory save failed'); return; }
          st.baseline = st.current;
          st.exists = true;
          agentMemoryInput(name, st.current);
          toast('OK');
      }).catch(function (e) { toast(String(e)); });
}

/* ── LCD Shortcuts ───────────────────────────────────────────────────── */

function agentRenderShortcuts() {
    const box = document.getElementById('ag-sc-list');
    const addBtn = document.getElementById('ag-sc-add-btn');
    if (addBtn) addBtn.disabled = window.agentShortcuts.length >= 4;
    if (!box) return;
    if (!window.agentShortcuts.length) {
        box.innerHTML = '<div class="ag-mem-empty">' + esc(agentT('ag.sc_empty', 'No shortcuts yet.')) + '</div>';
        return;
    }
    box.innerHTML = window.agentShortcuts.map(function (s, idx) {
        return '<div class="ag-sc-row">' +
            '<div class="ag-sc-top">' +
                '<div class="ag-field"><label>' + esc(agentT('ag.sc_id', 'ID')) + '</label>' +
                    '<input class="store-search" value="' + esc(s.id) + '" oninput="agentShortcutEdit(' + idx + ',\'id\',this.value)" placeholder="goodnight" /></div>' +
                '<div class="ag-field"><label>' + esc(agentT('ag.sc_label', 'Button Label')) + '</label>' +
                    '<input class="store-search" value="' + esc(s.label) + '" oninput="agentShortcutEdit(' + idx + ',\'label\',this.value)" placeholder="晚安检查" /></div>' +
                '<button class="btn-sm" type="button" onclick="agentShortcutRemove(' + idx + ')">' + esc(agentT('ag.delete', 'Delete')) + '</button>' +
            '</div>' +
            '<div class="ag-field"><label>' + esc(agentT('ag.sc_prompt', 'Prompt for Agent')) + '</label>' +
                '<input class="store-search" value="' + esc(s.prompt) + '" oninput="agentShortcutEdit(' + idx + ',\'prompt\',this.value)" /></div>' +
        '</div>';
    }).join('');
}

function agentShortcutEdit(idx, field, val) {
    if (window.agentShortcuts[idx]) window.agentShortcuts[idx][field] = val;
}

function agentShortcutAdd() {
    if (window.agentShortcuts.length >= 4) return;
    window.agentShortcuts.push({ id: 'sc_' + (window.agentShortcuts.length + 1), label: '', prompt: '' });
    agentRenderShortcuts();
}

function agentShortcutRemove(idx) {
    window.agentShortcuts.splice(idx, 1);
    agentRenderShortcuts();
}

function agentSaveShortcuts() {
    const list = window.agentShortcuts.map(function (s) {
        return { id: (s.id || '').trim(), label: (s.label || '').trim(), prompt: (s.prompt || '').trim() };
    }).filter(function (s) { return s.id && s.prompt; });
    agentPutConfig({ lcd_shortcuts: list });
}
