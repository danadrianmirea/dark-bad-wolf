// Runs in a private WebKit world. Arguments are supplied by the browser.
if (window !== window.top || location.origin !== site || location.pathname !== path ||
    !isSecureContext || !window.webkit?.messageHandlers?.[channel]) return false;

const scope = JSON.stringify([site, path, token]);
if (globalThis.badwolfAutofillScope === scope) return true;
globalThis.badwolfAutofillScope = scope;
const handler = window.webkit.messageHandlers[channel];
const edited = new WeakSet();
const filled = new WeakSet();
const sensitive = /(?:password|passcode|(?:^|[-_])pin(?:$|[-_])|otp|one.?time|verif|security.?code|token|secret|captcha|card|cc[-_]|cvv|cvc|iban|bank|social.?security|ssn|passport|tax.?id|recovery)/i;

function active(field) {
    return !field.disabled && !field.readOnly && field.getClientRects().length > 0 &&
        !field.closest('[hidden],[inert],[aria-hidden="true"]') &&
        getComputedStyle(field).visibility === 'visible';
}
function formAction(form, submitter) {
    try {
        const action = new URL(submitter?.hasAttribute('formaction') ? submitter.formAction :
            form.action || location.href, location.href);
        const method = submitter?.getAttribute('formmethod') || form.method;
        return action.origin === site && method !== 'dialog' ? action : null;
    } catch { return null; }
}
function fields(form, submitter) {
    const action = formAction(form, submitter);
    if (!action) return null;
    const controls = Array.from(form.elements).filter(field =>
        ['INPUT', 'SELECT', 'TEXTAREA'].includes(field.tagName));
    const passwords = controls.filter(field => field.type === 'password');
    const login = passwords.length === 1 && passwords[0].autocomplete !== 'new-password';
    const method = (submitter?.getAttribute('formmethod') || form.method).toLowerCase();
    const counts = new Map();
    const fields = [];
    for (const field of controls) {
        const name = field.name || field.id || (field.type === 'password' ? 'password' : '');
        if (!name || field.autocomplete === 'off') continue;
        if (field.type === 'password') {
            if (!login || method !== 'post') continue;
        } else {
            if (!['text', 'email', 'tel', 'url', 'search', 'number', 'date',
                  'textarea', 'select-one'].includes(field.type)) continue;
            const labels = Array.from(field.labels || [], label => label.textContent).join(' ');
            if (sensitive.test([name, field.autocomplete, field.placeholder, labels].join(' '))) continue;
        }
        const key = JSON.stringify([action.pathname, form.id || form.name || '',
            method, field.type, name]);
        counts.set(key, (counts.get(key) || 0) + 1);
        fields.push({field, key});
    }
    return fields.filter(({key}) => counts.get(key) === 1);
}
function set(field, value) {
    if (!active(field) || field.value || edited.has(field) || filled.has(field)) return;
    if (field.type === 'select-one' && !Array.from(field.options).some(option =>
        !option.disabled && option.value === value)) return;
    filled.add(field);
    field.value = value;
    for (const type of ['input', 'change']) field.dispatchEvent(new Event(type, {bubbles: true}));
}
function scan() {
    if (location.origin !== site || location.pathname !== path) return;
    for (const form of document.forms) {
        if (Array.from(form.elements).some(field =>
            field.hasAttribute('formaction') && !formAction(form, field))) continue;
        const list = fields(form);
        if (!list) continue;
        const account = list.find(({field}) => field.autocomplete === 'username') ||
            list.find(({field}) => ['email', 'text', 'tel'].includes(field.type));
        const otherAccount = account?.field.value && Object.hasOwn(saved, account.key) &&
            account.field.value !== saved[account.key];
        for (const {field, key} of list)
            if (Object.hasOwn(saved, key) && (field.type !== 'password' || !otherAccount))
                set(field, saved[key]);

        // Reuse a manually saved login on a single, matching sign-in form.
        const password = list.find(({field}) => field.type === 'password')?.field;
        if (!legacyPass || !password || !active(password) || password.value ||
            document.querySelectorAll('input[type=password]').length !== 1) continue;
        const names = list.map(({field}) => field);
        const username = names.find(field => field.autocomplete === 'username') ||
            names.find(field => ['text', 'email', 'tel'].includes(field.type));
        if (username?.value && username.value !== legacyUser) continue;
        if (username && legacyUser) set(username, legacyUser);
        set(password, legacyPass);
    }
}
function noteEdit(event) {
    if (event.isTrusted) edited.add(event.target);
}
document.addEventListener('input', noteEdit, true);
document.addEventListener('change', noteEdit, true);
document.addEventListener('submit', event => {
    if (!event.isTrusted || location.origin !== site || location.pathname !== path ||
        globalThis.badwolfAutofillScope !== scope) return;
    const entries = fields(event.target, event.submitter);
    if (!entries?.some(({field}) => edited.has(field) && active(field))) return;
    const values = {};
    let changed = false;
    for (const {field, key} of entries) {
        if (!active(field) || !field.value || field.value.length > 4096 ||
            Object.keys(values).length >= 40) continue;
        if (!edited.has(field) && !filled.has(field)) continue;
        values[key] = field.value;
        if (field.value !== saved[key]) changed = true;
    }
    if (changed) handler.postMessage({token, values});
}, true);

let pending = false;
const observer = new MutationObserver(() => {
    if (pending) return;
    pending = true;
    setTimeout(() => { pending = false; scan(); }, 120);
});
observer.observe(document.documentElement, {subtree: true, childList: true, attributes: true,
    attributeFilter: ['class', 'hidden', 'disabled', 'readonly', 'type']});
scan();
return true;
