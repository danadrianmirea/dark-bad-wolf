// Runs in a private WebKit world. Arguments are supplied by the browser.
const google = site === 'https://accounts.google.com';
if (window !== window.top || location.origin !== site ||
    !isSecureContext || !window.webkit?.messageHandlers?.[channel]) return false;

const scope = JSON.stringify([site, token]);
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
        const key = JSON.stringify([login ? 'login' : 'form', field.type, name]);
        const oldKey = JSON.stringify([action.pathname, form.id || form.name || '',
            method, field.type, name]);
        counts.set(key, (counts.get(key) || 0) + 1);
        fields.push({field, key, oldKey});
    }
    return fields.filter(({key}) => counts.get(key) === 1);
}
function set(field, value) {
    if (!active(field) || field.value || edited.has(field) || filled.has(field)) return;
    if (field.type === 'select-one' && !Array.from(field.options).some(option =>
        !option.disabled && option.value === value)) return;
    filled.add(field);
    const prototype = field.tagName === 'INPUT' ? HTMLInputElement.prototype :
        field.tagName === 'TEXTAREA' ? HTMLTextAreaElement.prototype : HTMLSelectElement.prototype;
    Object.getOwnPropertyDescriptor(prototype, 'value').set.call(field, value);
    for (const type of ['input', 'change']) field.dispatchEvent(new Event(type, {bubbles: true}));
}
let googleIdentifier = pendingIdentifier;
let googleSubmission = '';
const googleUser = saved['google-user'] || legacyUser;
const googleLastUser = saved['google-last-user'] || googleUser;
const googlePassword = saved['google-user'] ? saved['google-password'] : legacyPass;
function accountKey(value) {
    const name = (value || '').trim().toLowerCase();
    return /^[a-z0-9.]+$/.test(name) ? name + '@gmail.com' : name;
}
function googleFields() {
    const identifier = document.querySelector('input#identifierId:is([type=email],[type=text],:not([type]))');
    const password = document.querySelector('input[type=password][name=Passwd]');
    return {identifier, password};
}
function googleAccount() {
    const profile = document.querySelector('#profileIdentifier');
    const address = profile?.getAttribute('data-email') ||
        profile?.querySelector('[data-email]')?.getAttribute('data-email') ||
        profile?.textContent.match(/[^\s@]+@[^\s@]+/)?.[0];
    return address || googleIdentifier;
}
function fillGoogle() {
    const {identifier, password} = googleFields();
    if (identifier && googleLastUser) set(identifier, googleLastUser);
    if (password && googleUser && googlePassword &&
        accountKey(googleAccount()) === accountKey(googleUser)) set(password, googlePassword);
}
function captureGoogle(stage) {
    if (globalThis.badwolfAutofillScope !== scope || location.origin !== site) return;
    const {identifier, password} = googleFields();
    if (stage === 'identifier' && identifier && active(identifier) && identifier.value) {
        googleIdentifier = identifier.value.trim();
        handler.postMessage({token, identifier: googleIdentifier});
    }
    if (stage === 'password' && password && active(password) && edited.has(password) && password.value) {
        const account = googleAccount();
        if (!account || password.value.length > 4096 ||
            (accountKey(account) === accountKey(googleUser) && password.value === googlePassword) ||
            googleSubmission === password.value) return;
        googleSubmission = password.value;
        handler.postMessage({token, values: {'google-user': account, 'google-password': password.value}});
    }
}
if (google) {
    document.addEventListener('click', event => {
        if (!event.isTrusted) return;
        if (event.target.closest('#identifierNext')) captureGoogle('identifier');
        if (event.target.closest('#passwordNext')) captureGoogle('password');
    }, true);
    document.addEventListener('keydown', event => {
        if (!event.isTrusted || event.key !== 'Enter' || event.isComposing || event.repeat) return;
        const {identifier, password} = googleFields();
        if (event.target === identifier) captureGoogle('identifier');
        if (event.target === password) captureGoogle('password');
    }, true);
}
function usernameField(list) {
    return list.find(({field}) => field.autocomplete.split(/\s+/).includes('username')) ||
        (list.some(({field}) => field.type === 'password') &&
         list.find(({field}) => /^(user(name)?|email|identifier|login|loginfmt)$/i.test(field.name || field.id))) ||
        (list.some(({field}) => field.type === 'password') &&
         list.find(({field}) => ['email', 'text', 'tel'].includes(field.type)));
}
function storedValue({key, oldKey}) {
    return saved[key] ?? (location.pathname === path ? saved[oldKey] : undefined);
}
function scan() {
    if (globalThis.badwolfAutofillScope !== scope || location.origin !== site) return;
    if (google) { fillGoogle(); return; }
    for (const form of document.forms) {
        if (Array.from(form.elements).some(field =>
            field.hasAttribute('formaction') && !formAction(form, field))) continue;
        const list = fields(form);
        if (!list) continue;
        const account = usernameField(list);
        const username = account?.field;
        const password = list.find(({field}) => field.type === 'password');
        for (const entry of list) {
            if (entry === account || entry === password) continue;
            const value = storedValue(entry);
            if (value !== undefined) set(entry.field, value);
        }

        const savedUser = saved['site-login-user'] || legacyUser ||
            (account ? storedValue(account) : '') || '';
        const lastUser = saved['site-last-user'] || savedUser;
        if (username && lastUser) set(username, lastUser);
        if (!password || document.querySelectorAll('input[type=password]').length !== 1) continue;
        const secret = saved['site-login-password'] || legacyPass || storedValue(password);
        const sameAccount = username ? savedUser && username.value === savedUser :
            password.field.autocomplete === 'current-password';
        if (secret && sameAccount) set(password.field, secret);
    }
}
function noteEdit(event) {
    if (event.isTrusted) edited.add(event.target);
}
document.addEventListener('input', noteEdit, true);
document.addEventListener('change', noteEdit, true);
document.addEventListener('submit', event => {
    if (google) {
        if (event.isTrusted) {
            captureGoogle('identifier');
            captureGoogle('password');
        }
        return;
    }
    if (!event.isTrusted || location.origin !== site ||
        globalThis.badwolfAutofillScope !== scope) return;
    const entries = fields(event.target, event.submitter);
    if (!entries?.some(({field}) => edited.has(field) && active(field))) return;
    const values = {};
    let changed = false;
    const account = usernameField(entries)?.field;
    const password = entries.find(({field}) => field.type === 'password')?.field;
    if (account && active(account) && edited.has(account) && account.value &&
        account.value !== saved['site-last-user'])
        handler.postMessage({token, identifier: account.value});
    if (account?.value && password && active(password) && edited.has(password) &&
        password.value && password.value.length <= 4096 &&
        (account.value !== saved['site-login-user'] || password.value !== saved['site-login-password'])) {
        values['site-login-user'] = account.value;
        values['site-login-password'] = password.value;
        changed = true;
    }
    for (const entry of entries) {
        const {field, key} = entry;
        if (field === account || field.type === 'password' ||
            !active(field) || !field.value || field.value.length > 4096 ||
            Object.keys(values).length >= 40) continue;
        if (!edited.has(field) && !filled.has(field)) continue;
        values[key] = field.value;
        if (field.value !== storedValue(entry) || !Object.hasOwn(saved, key)) changed = true;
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
