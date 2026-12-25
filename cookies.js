// Run in a private WebKit script world in each web frame.
(() => {
    'use strict';
    if (!/^https?:$/.test(location.protocol)) return;

    const normalize = text => (text || '').normalize('NFD')
        .replace(/[\u0300-\u036f]/g, '').toLowerCase()
        .replace(/\s+/g, ' ').trim().replace(/[.!]+$/, '');
    const buttons = 'button, [role="button"], input[type="button"], input[type="submit"]';
    const providers = [
        '#onetrust-banner-sdk #onetrust-accept-btn-handler',
        '#CybotCookiebotDialog #CybotCookiebotDialogBodyLevelButtonLevelOptinAllowAll',
        '#didomi-host #didomi-notice-agree-button',
        '.cky-consent-container .cky-btn-accept',
        '#cmplz-cookiebanner-container .cmplz-accept',
        '[data-testid="uc-accept-all-button"]'
    ].join(',');
    const banners = [
        'dialog', '[role="dialog"]', '[role="alertdialog"]', '[role="banner"]',
        '[id*="cookie" i]', '[class*="cookie" i]',
        '[id*="consent" i]', '[class*="consent" i]',
        '#onetrust-banner-sdk', '#didomi-host', '.fc-consent-root', 'rpl-modal-card',
        '[aria-label*="cookie" i]', '[data-testid*="cookie" i]',
        '.qc-cmp2-container', '#usercentrics-root'
    ].join(',');
    const google = /^(consent\.(google|youtube)\.com|www\.(google\.com|google\.ro|youtube\.com))$/.test(location.hostname);
    const accept = /^(accept all( cookies)?|allow all( cookies)?|accept cookies|allow cookies|accept|i agree|agree|agree and continue|accept and continue|accept toate( cookie-urile)?|accepta toate( cookie-urile)?|acceptati toate( cookie-urile)?|permite toate( cookie-urile)?|sunt de acord|de acord|accept tot|accepta tot|acceptati tot|tout accepter|alle akzeptieren|aceptar todo|accetta tutto)$/;
    const forbidden = /\b(terms (of (use|service)|and conditions)|termeni(i)? si conditii|subscription|purchase|payment|newsletter|contract|age verification)\b/;
    const attempts = new WeakMap();
    const seenRoots = new WeakSet();
    const reddit = /^(www\.)?reddit\.com$/.test(location.hostname);
    const cookieContext = /\b(cookies?|cookie-uri|galletas|cookies?[- ]einstellungen)\b/;
    const modal = 'dialog,[role="dialog"],[role="alertdialog"],rpl-modal-card';

    function parentAcrossShadow(node) {
        return node.parentElement || node.getRootNode().host || null;
    }
    function closestBanner(node) {
        for (; node; node = parentAcrossShadow(node))
            if (node.matches(banners)) return node;
        return null;
    }
    function tryClick(button) {
        const previous = attempts.get(button) || {count: 0, next: 0};
        if (previous.count >= 3 || previous.next > performance.now() || !actionable(button)) return false;
        attempts.set(button, {count: previous.count + 1, next: performance.now() + 1800});
        button.click();
        return true;
    }

    // DOM clicks work outside the viewport, including inside scrollable dialogs.
    // Skip disabled controls and inactive copies of responsive banners.
    function actionable(el) {
        if (el.matches(':disabled') || getComputedStyle(el).visibility !== 'visible') return false;
        for (let node = el; node; node = parentAcrossShadow(node)) {
            if (node.matches('[hidden],[inert],[aria-disabled="true"],[aria-hidden="true"]') ||
                getComputedStyle(node).display === 'none') return false;
        }
        return true;
    }

    // Read text nodes separately so an adjacent button cannot turn
    // "Cookies" and "Accept all" into the single word "CookiesAccept".
    function bannerText(box) {
        const nodes = document.createTreeWalker(box, NodeFilter.SHOW_TEXT);
        const parts = [box.getAttribute('aria-label'), box.getAttribute('title')];
        while (nodes.nextNode()) {
            if (!nodes.currentNode.parentElement.closest('script,style,template,[hidden]'))
                parts.push(nodes.currentNode.data);
        }
        return normalize(parts.join(' '));
    }

    // Google's homepage uses stable action IDs across translations. Wait for
    // its event handlers and retry briefly if the first click does nothing.
    const googleHome = /^(www\.)?google\.(com|ro)$/.test(location.hostname);
    function scan(root) {
        if (root === document && googleHome) {
            const button = root.querySelector('button#L2AGLb');
            const dialog = button?.closest('[role="dialog"], dialog, #CXQnmb');
            if (dialog && dialog.querySelector('#W0wltc, #VnjCcb')) {
                return document.readyState === 'complete' && tryClick(button);
            }
        }
        if (root === document && reddit) {
            const dialog = root.querySelector('#data-protection-consent-dialog');
            const button = dialog?.querySelector('button[slot="primary-button"][actioned]');
            if (dialog?.querySelector('button[slot="secondary-button"]') &&
                dialog.querySelector('#data-protection-consent-initial-title, #data-protection-consent-reprompt-title') &&
                actionable(dialog)) {
                return button ? tryClick(button) : false;
            }
        }

        for (const el of root.querySelectorAll(buttons)) {
            if (el.closest('a[href]')) continue;
            const label = normalize(el.tagName === 'INPUT' ? el.value :
                el.getAttribute('aria-label') || el.textContent);
            if (!accept.test(label)) continue;
            const knownProvider = el.matches(providers);
            let box = closestBanner(parentAcrossShadow(el));
            while (box && !knownProvider && !cookieContext.test(bannerText(box))) {
                if (box.matches(modal)) break;
                box = closestBanner(parentAcrossShadow(box));
            }
            if (!box && google && el.closest('form, #L2AGLb')) box = document.body;
            if (!box && knownProvider) box = parentAcrossShadow(el);
            if (!box || box.querySelector('input[type=password],input[type=email],input[type=tel]')) continue;
            const text = bannerText(box);
            if (forbidden.test(text) || (!cookieContext.test(text) && !knownProvider)) continue;
            if (tryClick(el)) return true;
        }
        for (const el of root.querySelectorAll('*')) {
            if (!el.shadowRoot) continue;
            watch(el.shadowRoot);
            if (scan(el.shadowRoot)) return true;
        }
        return false;
    }

    // Keep watching for late handlers and follow-up cookie dialogs.
    let pending;
    const observer = new MutationObserver(schedule);
    function schedule() {
        if (!pending) pending = setTimeout(check, 250);
    }
    function watch(root) {
        if (seenRoots.has(root)) return;
        seenRoots.add(root);
        observer.observe(root, {subtree: true, childList: true, attributes: true,
            attributeFilter: ['hidden', 'aria-hidden', 'open', 'actioned']});
    }
    function check() {
        pending = null;
        scan(document);
    }
    watch(document);
    if (document.readyState !== 'complete') window.addEventListener('load', schedule, {once: true});
    const retry = setInterval(schedule, 1500);
    setTimeout(() => {
        observer.disconnect();
        clearTimeout(pending);
        clearInterval(retry);
        window.removeEventListener('load', schedule);
    }, 45000);
    check();
})();
