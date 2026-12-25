import re,json,pathlib
domains=set(pathlib.Path('ad-domains.txt').read_text().split())
assert all(re.fullmatch('[a-zA-Z0-9.-]+',x) for x in domains)
rules=[{'trigger':{'url-filter':r'^https?://([^/]*\.)?'+x.replace('.',r'\.')+r'[:/]'},'action':{'type':'block'}} for x in sorted(domains)]
rules.append({'trigger':{'url-filter':r'/ads/','resource-type':['image','script','raw','media']},'action':{'type':'block'}})
rules.append({'trigger':{'url-filter':'.*'},'action':{'type':'css-display-none','selector':'ins.adsbygoogle, [id^="div-gpt-ad-"], .ad-banner, .advertisement'}})
pathlib.Path('content-filters.json').write_text(json.dumps(rules))
print(len(domains))
