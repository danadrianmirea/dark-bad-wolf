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
        '#onetrust-banner-sdk', '#didomi-host', '.fc-consent-root',
        '.qc-cmp2-container', '#usercentrics-root'
    ].join(',');
    const google = /^(consent\.(google|youtube)\.com|www\.(google\.com|google\.ro|youtube\.com))$/.test(location.hostname);
    const accept = /^(accept all( cookies)?|allow all( cookies)?|accept cookies|allow cookies|accept|i agree|agree|agree and continue|accept and continue|accept toate( cookie-urile)?|accepta toate( cookie-urile)?|acceptati toate( cookie-urile)?|permite toate( cookie-urile)?|sunt de acord|de acord|accept tot|accepta tot|acceptati tot|tout accepter|alle akzeptieren|aceptar todo|accetta tutto)$/;
    const forbidden = /\b(terms (of (use|service)|and conditions)|termeni(i)? si conditii|subscription|purchase|payment|newsletter|contract|age verification)\b/;
    const clicked = new WeakSet();

    // DOM clicks work outside the viewport, including inside scrollable dialogs.
    // Skip disabled controls and inactive copies of responsive banners.
    function actionable(el) {
        if (el.matches(':disabled') || el.closest('[hidden],[inert],[aria-disabled="true"],[aria-hidden="true"]')) return false;
        if (getComputedStyle(el).visibility !== 'visible') return false;
        for (let node = el; node; node = node.parentElement) {
            if (getComputedStyle(node).display === 'none') return false;
        }
        return true;
    }

    // Read text nodes separately so an adjacent button cannot turn
    // "Cookies" and "Accept all" into the single word "CookiesAccept".
    function bannerText(box) {
        const nodes = document.createTreeWalker(box, NodeFilter.SHOW_TEXT);
        const parts = [];
        while (nodes.nextNode()) {
            if (!nodes.currentNode.parentElement.closest('script,style,template,[hidden]'))
                parts.push(nodes.currentNode.data);
        }
        return normalize(parts.join(' '));
    }

    // Google's homepage uses stable action IDs across translations. Wait for
    // its event handlers and retry briefly if the first click does nothing.
    const googleHome = /^(www\.)?google\.(com|ro)$/.test(location.hostname);
    let attempts = 0;
    let nextAttempt = 0;
    function scan(root) {
        if (googleHome && root === document) {
            const button = document.querySelector('button#L2AGLb');
            const dialog = button?.closest('[role="dialog"], dialog, #CXQnmb');
            if (dialog && dialog.querySelector('#W0wltc, #VnjCcb')) {
                if (document.readyState === 'complete' && attempts < 3 &&
                    performance.now() >= nextAttempt && actionable(button)) {
                    attempts++;
                    nextAttempt = performance.now() + 2000;
                    button.click();
                }
                return false;
            }
        }
        const candidates = new Set(root.querySelectorAll(providers));
        for (const box of root.querySelectorAll(banners)) {
            for (const el of box.querySelectorAll(buttons)) candidates.add(el);
            if (box.shadowRoot && scan(box.shadowRoot)) return true;
        }
        if (google) {
            for (const el of root.querySelectorAll('form button, #L2AGLb')) candidates.add(el);
        }
        for (const el of candidates) {
            if (clicked.has(el) || !el.matches(buttons) || el.closest('a[href]')) continue;
            const label = normalize(el.tagName === 'INPUT' ? el.value :
                el.textContent.trim() || el.getAttribute('aria-label'));
            if (!accept.test(label) || !actionable(el)) continue;
            let box = el.parentElement?.closest(banners);
            while (box && !el.matches(providers) && !/\bcookies?\b/i.test(bannerText(box))) {
                if (box.matches('dialog,[role="dialog"],[role="alertdialog"]')) break;
                box = box.parentElement?.closest(banners);
            }
            if (!box && google && el.closest('form, #L2AGLb')) box = document.body;
            if (!box && el.matches(providers)) box = el.parentElement;
            if (!box || box.querySelector('input[type=password],input[type=email],input[type=tel]')) continue;
            const text = bannerText(box);
            if (forbidden.test(text) || (!/\bcookies?\b/.test(text) && !el.matches(providers))) continue;
            if (!/all|toate|tot|tout|alle|todo|tutto/.test(label) &&
                /manage preferences|save preferences|salveaza preferintele/.test(label)) continue;
            clicked.add(el);
            el.click();
            return true;
        }
        return false;
    }

    // Batch DOM changes from late-loading consent managers. Stop after one click.
    let pending;
    const observer = new MutationObserver(() => {
        if (!pending) pending = setTimeout(check, 200);
    });
    function stop() {
        observer.disconnect();
        clearTimeout(pending);
        clearInterval(retry);
    }
    function check() {
        pending = null;
        if (scan(document)) stop();
    }
    observer.observe(document, {subtree: true, childList: true, attributes: true,
        attributeFilter: ['hidden', 'aria-hidden', 'open']});
    if (googleHome) window.addEventListener('load', () => {
        if (!pending) pending = setTimeout(check, 100);
    }, {once: true});
    const retry = setInterval(check, 1500);
    setTimeout(stop, 30000);
    check();
})();
