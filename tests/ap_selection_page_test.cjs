const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const vm = require('node:vm');
const zlib = require('node:zlib');

const root = path.resolve(__dirname, '..');
const source = fs.readFileSync(path.join(root, 'html/ap_home.html'), 'utf8');
const header = fs.readFileSync(path.join(root, 'html/htmls.h'), 'utf8');
const array = header.match(/const uint8_t ap_home_html_gz\[\] PROGMEM = \{([\s\S]*?)\};/)[1];
const generated = zlib.gunzipSync(Buffer.from(array.match(/0x[0-9a-f]{2}/g).map(n => parseInt(n, 16)))).toString();

for (const html of [source, generated]) {
    const fields = Object.fromEntries(['ssid', 'pass', 'setupCode', 'msg', 'butt'].map(id => [id, {value: ''}]));
    const requests = [];
    const context = vm.createContext({
        document: {getElementById: id => fields[id], querySelectorAll: () => []},
        setTimeout() {}, setInterval() {}, alert(message) { throw Error(message); },
        XMLHttpRequest: class {
            open(method, url) { this.method = method; this.url = url; }
            setRequestHeader() {}
            send(body) { requests.push({method: this.method, url: this.url, body}); }
        }
    });
    vm.runInContext(html.match(/<script[^>]*>([\s\S]*?)<\/script>/)[1], context);
    const networks = [['Mesh', 'weak', -80, 1], ['Other', 'other', -60, 6],
        ['Mesh', 'strong', -45, 11], ['', 'hidden', -20, 1], ['mesh', 'different', -70, 3]];
    context.networks = networks;
    vm.runInContext('ssids=uniqueNetworks(networks);sel(0)', context);
    assert.equal(fields.ssid.value, 'Mesh');
    assert.equal(JSON.stringify(context.ssids.map(row => row[0])), '["Mesh","Other","mesh"]');
    assert.equal(context.ssids[0][2], -45);
    assert.equal(networks[0][2], -80);
    fields.pass.value = 'p&=+ word';
    vm.runInContext('sf()', context);
    assert.deepEqual(requests.pop(), {method: 'POST', url: 'ccap', body: 'ssid=Mesh&pass=p%26%3D%2B%20word'});
    fields.ssid.value = 'Hidden WiFi';
    fields.setupCode.value = 'abcd1234';
    vm.runInContext('protectedAP=true;sf()', context);
    assert.deepEqual(requests.pop(), {method: 'POST', url: 'ccap', body: 'ssid=Hidden%20WiFi&pass=p%26%3D%2B%20word&code=ABCD1234'});
    assert.doesNotMatch(html, /id=['"]?(?:bssid|channel)\b/i);
}
console.log('PASS source and generated setup page: strongest per SSID, manual hidden SSID, protected POST, no AP pin');
