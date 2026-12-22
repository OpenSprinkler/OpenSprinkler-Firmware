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
    const fields = Object.fromEntries(['ssid', 'pass', 'setupCode', 'setupCodeGroup', 'scanAgain', 'msg', 'butt'].map(id => [id, {value: ''}]));
    const table = {};
    const requests = [];
    let lastXhr;
    const context = vm.createContext({
        document: {getElementById: id => fields[id], querySelectorAll: () => [], querySelector: () => table},
        setTimeout() {}, setInterval() {}, clearTimeout() {}, clearInterval() {}, alert(message) { throw Error(message); },
        sessionStorage: {getItem: () => 'ABCD1234', removeItem() {}},
        XMLHttpRequest: class {
            open(method, url) { this.method = method; this.url = url; }
            setRequestHeader() {}
            send(body) { lastXhr=this;requests.push({method: this.method, url: this.url, body}); }
        }
    });
    function reply(body, status=200) {
        lastXhr.readyState=4;lastXhr.status=status;
        lastXhr.responseText=typeof body==='string'?body:JSON.stringify(body);
        lastXhr.onreadystatechange();
    }
    vm.runInContext(html.match(/<script[^>]*>([\s\S]*?)<\/script>/)[1], context);
    assert.equal(fields.setupCode.value,'ABCD1234');
    assert.doesNotMatch(html, /<[^>]*id=['"]?setupCodeGroup['"]?[^>]*\bhidden\b/i);
    vm.runInContext('loadSSIDs()',context);
    reply('{"scanned":[["Bob"s WiFi"]]}');
    assert.match(table.innerHTML,/Enter the SSID manually/);
    assert.notEqual(fields.setupCodeGroup.hidden,true);
    fields.ssid.value='Bob"s WiFi';fields.pass.value='password';
    vm.runInContext('sf()',context);
    assert.deepEqual(requests.pop(),{method:'POST',url:'ccap',body:'ssid=Bob%22s%20WiFi&pass=password&code=ABCD1234'});
    reply({result:48});
    fields.setupCode.value='';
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
    reply({result:1});
    vm.runInContext('tryConnect()',context);
    assert.equal(requests.pop().url,'jtap?poll=1');
    reply({ip:0,error:'network_not_found'});
    assert.match(fields.msg.textContent,/Network not found/);
    assert.equal(fields.butt.disabled,false);
    fields.ssid.value = 'Hidden WiFi';
    fields.setupCode.value = 'abcd1234';
    vm.runInContext('protectedAP=true;sf()', context);
    assert.deepEqual(requests.pop(), {method: 'POST', url: 'ccap', body: 'ssid=Hidden%20WiFi&pass=p%26%3D%2B%20word&code=ABCD1234'});
    reply({result:1});
    vm.runInContext('tryConnect()',context);
    assert.deepEqual(requests.pop(),{method:'POST',url:'jtap',body:'poll=1&code=ABCD1234'});
    reply({ip:0x0201a8c0,error:''});
    assert.equal(fields.butt.textContent,'Finish');
    fields.butt.onclick();
    assert.deepEqual(requests.pop(),{method:'POST',url:'jtap',body:'code=ABCD1234'});
    reply({ip:0x0201a8c0,error:''});
    assert.equal(fields.butt.textContent,'Go to 192.168.1.2');
    vm.runInContext('loadSSIDs(true)',context);
    assert.deepEqual(requests.pop(),{method:'POST',url:'jsap',body:'refresh=1&code=ABCD1234'});
    reply({scanned:[],protected:1,scanning:1});
    assert.match(table.innerHTML,/Scanning/);
    vm.runInContext('loadSSIDs()',context);
    reply('{"scanned":[["Bob"s WiFi"]]}');
    assert.match(table.innerHTML,/Enter the SSID manually/);
    assert.equal(fields.setupCodeGroup.hidden,false);
    vm.runInContext('loadSSIDs()',context);
    reply({protected:1});
    assert.equal(fields.setupCodeGroup.hidden,false);
    assert.doesNotMatch(html, /id=['"]?(?:bssid|channel)\b/i);
}
console.log('PASS source and generated setup page: SSID selection, code transfer, malformed scan, refresh, failed join retry, explicit Finish');
