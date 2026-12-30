/* Shared web timing constants (ms), loaded first. */
const ONE_SECOND_MS = 1000;

/* Global draft protection: background/polling refreshes must never overwrite
 * an input the user is typing in or has left unsaved. Any input/change marks
 * the control with data-mh-draft; the mark is cleared by the field's own save,
 * cancel, or view switch. */
(function () {
    const DRAFT_ATTR = 'data-mh-draft';
    let bound = false;
    function markDraft(e) {
        const el = e.target;
        if (el && el.matches && el.matches('input, select, textarea')) {
            el.setAttribute(DRAFT_ATTR, '1');
        }
    }
    function bindDraftTracking() {
        if (bound) return;
        bound = true;
        document.addEventListener('input', markDraft, true);
        document.addEventListener('change', markDraft, true);
    }
    /* True only while a control inside root has keyboard focus. Used to guard
     * innerHTML rebuilds: a saved form must still refresh normally once the
     * user clicks its Save button (which moves focus off the inputs). */
    window.mhIsTyping = function (root) {
        const active = document.activeElement;
        return !!(root && active && active.matches &&
            active.matches('input, select, textarea') &&
            root.contains && root.contains(active));
    };
    window.mhHasDraft = function (root) {
        bindDraftTracking();
        if (!root) return false;
        return window.mhIsTyping(root) || !!root.querySelector('[' + DRAFT_ATTR + ']');
    };
    window.mhSetValue = function (el, value) {
        if (!el) return;
        bindDraftTracking();
        if (el.hasAttribute(DRAFT_ATTR) || document.activeElement === el) return;
        if (el.value === value) return;
        el.value = value;
    };
    window.mhClearDraft = function (root) {
        if (!root) return;
        const list = root.nodeType ? root.querySelectorAll('[' + DRAFT_ATTR + ']')
            : (root.length != null ? root : []);
        for (let i = 0; i < list.length; i++) {
            list[i].removeAttribute(DRAFT_ATTR);
        }
    };
})();
