"""Integrationstests gegen einen eigenen lokalen Mock. Optional --shots VERZEICHNIS."""
import argparse
import gzip
import json
import os
import re
import secrets
import socket
import subprocess
import sys
import time
from pathlib import Path
from urllib.parse import parse_qsl
from playwright.sync_api import sync_playwright

root = Path(__file__).resolve().parents[1]
os.chdir(root)
args = argparse.ArgumentParser()
args.add_argument('--shots', type=Path)
shots = args.parse_args().shots
if shots:
    shots.mkdir(exist_ok=True, parents=True)
header = Path('firmware/valora/app_html.h').read_text()
for symbol, file in [('APP_HTML_GZ', 'index.html'), ('APP_CLASSIC_GZ', 'klassisch.html'), ('APP_ICON_PNG', 'icon.png')]:
    block = header.split(symbol + '[] PROGMEM = {')[1].split('};')[0]
    data = bytes(int(x, 16) for x in re.findall(r'0x(..)', block))
    assert f'{symbol}_LEN = {len(data)};' in header
    if symbol == 'APP_HTML_GZ':
        assert len(data) <= 150000
    assert (gzip.decompress(data) if symbol.endswith('GZ') else data) == (root / 'app' / file).read_bytes()
    print(symbol, len(data))
classic = Path('app/klassisch.html').read_text()
if subprocess.run(['git', 'rev-parse', '--verify', 'v0.4.8'], capture_output=True).returncode == 0:
    assert classic.encode() == subprocess.check_output(['git', 'show', 'v0.4.8:app/index.html'])
catalog = classic[classic.index('const SCENTS'):classic.index('const SCENE_ICONS')].strip()
assert catalog in Path('app/index.html').read_text()

with socket.socket() as sock:
    sock.bind(('127.0.0.1', 0))
    port = sock.getsockname()[1]
url = f'http://127.0.0.1:{port}'
secret = secrets.token_hex(8)
proc = subprocess.Popen([sys.executable, 'tools/mock_server.py', '--port', str(port)],
                        env={**os.environ, 'VALORA_MOCK_PASSWORD': secret})


def run(pw):
    browser = pw.chromium.launch()
    t = browser.new_page(viewport={'width': 393, 'height': 852})
    t.set_default_timeout(6000)
    ev, wait, fill, click = t.evaluate, t.wait_for_function, t.fill, t.click
    errors, dialogs, requests, external = [], [], [], []
    t.on('pageerror', lambda e: errors.append(e.stack))
    t.on('console', lambda m: errors.append(m.text) if m.type == 'error' and not m.text.startswith('Failed to load resource') else None)
    t.on('dialog', lambda d: (dialogs.append(d.message), d.accept()))
    t.on('request', lambda r: external.append(r.url) if not r.url.startswith(url + '/') else None)
    t.on('request', lambda r: requests.append((r.url.split('/api/')[-1], dict(parse_qsl(r.post_data or '', keep_blank_values=True)))) if r.method == 'POST' else None)
    t.add_init_script("""const realFetch=window.fetch;window.busy=0;window.peak=0;
      window.fetch=async(...a)=>{peak=Math.max(++busy,peak);try{return await realFetch(...a)}finally{busy--}}""")

    def mock(**opts):
        return t.request.post(url + '/mock', data=opts).json()

    def drain():
        ev('async()=>{await serial;await serial}')
        assert ev('peak<=1')
        assert not errors, errors

    def post(action, endpoint='set', **params):
        requests.clear()
        if action.startswith('!'):
            click(action[1:])
        else:
            ev(action)
        drain()
        assert requests and requests[0][0] == endpoint, (action, endpoint, [r[0] for r in requests])
        actual = requests[0][1]
        assert all(actual.get(k) == str(v) for k, v in params.items()), (action, list(actual))
        return actual

    def snap(k):
        t.wait_for_timeout(80)
        assert ev('document.documentElement.scrollWidth<=innerWidth'), k
        assert ev('!$("modal").open||$("modal").scrollWidth<=$("modal").clientWidth'), k
        if shots:
            t.screenshot(path=shots / f'{k}-{t.viewport_size["width"]}.png')

    def states(k):
        for w,h in ([(375,667),(1440,900),(393,852)] if shots else [(393,852)]):
            t.set_viewport_size(dict(width=w,height=h))
            snap(k)

    def reload():
        t.goto(url)
        wait('!!page')
        drain()

    for _ in range(60):
        if proc.poll() is not None:
            raise RuntimeError('Mock-Server beendet')
        try:
            if t.request.get(url).ok:
                break
        except Exception:
            time.sleep(.1)
    assert t.request.get(url + '/klassisch').body() == classic.encode()
    reload()
    assert ev('[Object.keys(SCENTS).length,LIB.length,KITS.length]') == [15, 41, 5]
    assert ev('async()=> (await document.fonts.load("650 30px Manrope","ÄÖÜäöüß0123456789")).length===1')
    assert ev("""async()=>{const img=new Image();
      img.src=getComputedStyle(q('#world .photo')).backgroundImage.slice(5,-2);
      await img.decode();return img.naturalWidth===img.naturalHeight&&img.naturalWidth>=1024}""")
    assert ev('S.fw') in Path('firmware/valora/config.h').read_text()
    assert t.request.post(url+'/api/channel', form={'ch': 4}).status == 400
    assert t.request.post(url+'/api/scenes', form={'data': 'x'*3001}).status == 400
    assert t.request.post(url+'/api/sched', form={'data': 'x'*1501}).status == 400
    assert t.request.post(url+'/api/set', form={'otapw': secrets.token_hex(4)+'|'+secret}).json() == {'error': 'Passwort falsch'}
    assert t.request.post(url+'/api/set', form={'fan': 10}).json()['fan'] == 20
    initial = ev('({sched:S.sched,scenes:S.scenes,scene:S.scene})')
    print('Katalog, Header, Fehlerfälle OK', flush=True)
    for w,h in [(393,852),(375,667),(1440,900)]:
        t.set_viewport_size(dict(width=w,height=h))
        for page in ['home','mix','light','clock','device','scenes']:
            ev(f"go('{page}')")
            if page == 'home':
                t.wait_for_timeout(1050)
            elif shots:
                t.wait_for_timeout(300)
            snap(page)
            if page == 'home':
                click('#cartridges')
                snap('cartridges')
                assert t.locator('#flacons button').count()==4
                click('#flacons button:nth-child(3)')
                assert ev("modalName==='slot2'")
                ev('dismiss()')
                click('[aria-label="Nächste Szene ansehen"]')
                if shots:
                    t.wait_for_timeout(570)
                snap('preview')
                click('[aria-label="Zur laufenden Auswahl"]')
        if shots:
            for art in ev('Array.from(new Set(LIB.map(s=>s.art)))'):
                ev("a=>{trip=LIB.findIndex(s=>s.art===a);updateTravel()}", art)
                t.wait_for_timeout(550)
                snap(art)
        if shots:
            ev('tripList=LIB;trip=0;updateTravel()')
            t.wait_for_timeout(550)
            snap('travel')
        for fn in ['startMenu','catalog','collections','custom','editScene','importRecipe','editPlan','rooms','identity','dosing','tests','touch','slot(0)','scents(1,false)','calibrate(2)','info','mqtt','wifi','firmware','timerMenu']:
            ev(fn if fn.endswith(')') else fn+'()')
            snap(fn)
            if fn == 'tests':
                assert ev("q('.stopbar').getBoundingClientRect().bottom<=innerHeight+1")
            ev('dismiss()')
        ev("go('home')")
        for state,attrs in [('off',dict(power=False)),('locked',dict(power=True,alock=True)),('empty',dict(alock=False))]:
            mock(state=attrs,nfc='empty' if state=='empty' else 'known')
            ev("enqueue(()=>request('state'))")
            snap(state)
        for label in ('none','unknown','known'):
            mock(nfc=label)
            ev("enqueue(()=>request('state'))")
            ev('slot(0)')
            snap(label)
            ev('dismiss()')
        drain()
        # NFC-Kontakt kurz weg, dann wieder da. Namen wiederherstellen, nicht starten.
        mock(nfc='empty')
        ev("enqueue(async()=>{await request('state');await syncScenes()})")
        assert ev("!plans()[0].on && plans()[0].scene===-1")
        mock(nfc='known')
        ev("enqueue(async()=>{await request('state');await syncScenes()})")
        assert ev("!plans()[0].on && planName(plans()[0])==='Morning Breeze'")
        mock(state=initial)
        reload()
    print('Layout und Dialoge OK', flush=True)
    t.set_viewport_size(dict(width=393,height=852))
    reload()
    # Vorschau per Geste darf weder einschalten noch die Intensität ändern.
    requests.clear()
    def swipe(selector):
        box=t.locator(selector).bounding_box()
        x,y=box['x']+box['width']*.75,box['y']+box['height']*.43
        t.mouse.move(x,y)
        t.mouse.down()
        t.mouse.move(x-110,y+4,steps=6)
        t.mouse.up()
    swipe('#face')
    drain()
    assert ev("peek==='Tropical Escape'&&S.scene===0&&S.intensity===55") and not requests
    swipe('#current')
    assert ev("peek==='Coastal Walk'&&page==='home'") and not requests
    click('[aria-label="Vorige Szene ansehen"]')
    post('!#previewing .primary',scene=1,power=1)
    assert ev("S.scene===1&&S.intensity===65&&!peek")
    click('#current')
    assert ev("page==='scenes'&&trip===1")
    swipe('#travel')
    assert ev('trip===2')
    click('#reel button:first-child')
    post('!#destination .primary',scene=0,power=1)
    click('#nextPlan')
    click('#week button:last-child')
    assert ev('focusDay===6')
    click('.back')
    assert ev("page==='home'")
    post('!#power',power=0)
    assert not ev('S.power')
    # Direktstart ohne einen einzigen ungesperrten Einschaltbefehl.
    def light_only():
        assert ev("raw.power&&raw.alock&&raw.led.on&&raw.logo.on&&raw.active===-1&&raw.fanOut===0")
        assert t.get_attribute('#fragrance','aria-checked')=='false'
        assert t.get_attribute('#lighting','aria-checked')=='true'
        assert t.is_disabled('#boost')

    def choose_profile(name):
        requests.clear()
        click('#gear')
        click('#startup')
        click('[data-mode='+name+']')
        click('.back')
        drain()
        assert ev('profile()')==name and not requests

    def light_start(action,**extra):
        expected={'alock':1,'led':1,'logo':1,**extra}
        actual=post(action,**expected)
        assert list(actual)==list(expected) and len(requests)==1
        light_only()

    assert ev('profile()')=='last'
    light_start('!#lighting',power=1)
    post('!#lighting',led=0,logo=0)
    assert ev('raw.power&&raw.alock&&!raw.led.on&&!raw.logo.on')
    assert 'Duft und Licht aus' in t.inner_text('#status')
    post('!#lighting',led=1,logo=1)
    light_only()
    post('!#power',power=0)
    assert post('!#power',power=1)=={'power':'1'}
    light_only()
    requests.clear()
    ev('window.origConfirm=window.confirm;window.confirm=()=>false')
    click('#fragrance')
    drain()
    assert not requests
    light_only()
    ev('window.confirm=window.origConfirm')
    post('!#fragrance',alock=0)
    assert 'trocken' in dialogs[-1] and ev('!raw.alock&&raw.led.on&&raw.logo.on')
    post('!#lighting',led=0,logo=0)
    assert ev('raw.power&&!raw.alock&&!raw.led.on&&!raw.logo.on')
    post('!#fragrance',alock=1)
    assert ev('raw.power&&raw.alock&&!raw.led.on&&!raw.logo.on&&raw.active===-1')
    post('!#power',power=0)
    post('!#fragrance',alock=0,led=0,logo=0,power=1)
    assert 'trocken' in dialogs[-1] and ev('raw.power&&!raw.alock&&!raw.led.on&&!raw.logo.on')
    choose_profile('light')
    assert ev('!raw.alock&&!raw.led.on&&!raw.logo.on')
    post('!#power',power=0)
    reload()
    assert ev('profile()')=='light'
    assert 'nur Licht' in t.inner_text('#status')
    light_start('!#pads button:nth-child(2)',power=1)
    post('!#power',power=0)
    click('#timer')
    light_start('!#sheet .stack button:first-child',timer=15)
    post('!#power',power=0)
    click('[aria-label="Nächste Szene ansehen"]')
    light_start('!#previewing .primary',scene=1,power=1)
    assert ev('raw.scene===1')
    choose_profile('idle')
    post('!#power',power=0)
    post('!#power',alock=1,led=0,logo=0,power=1)
    assert ev('raw.power&&raw.alock&&!raw.led.on&&!raw.logo.on&&raw.active===-1')
    choose_profile('last')
    post('!#fragrance',alock=0)
    post('!#lighting',led=1,logo=1)
    click('[aria-label="Vorige Szene ansehen"]')
    post('!#previewing .primary',scene=0,power=1)
    ev('dosing()')
    assert '6,6 s Nebel pro 30 s' in t.inner_text('#doseHint')
    ev('dismiss()')
    post('!#power',power=0)
    print('Direktstarts, Duftsperre, getrennte Ausgänge und Startprofile OK',flush=True)
    post('!#pads button:nth-child(2)',power=1)
    for i,minutes in enumerate([15,30,60,120]):
        click('#timer')
        post(f'!#sheet .stack button:nth-child({i+1})',timer=minutes)
        assert abs(ev('S.timer')-minutes*60)<=1
    click('#timer')
    post('!#sheet .border',timer=0)
    post('!#boost',boost=10)
    assert ev('S.intensity===100 && S.boost>590')
    post('!#boost',boost=0)
    assert ev('S.intensity===55')
    mock(delay=370)
    requests.clear()
    ev("""()=>{poll();let el=q('input[type=range]');for(let i=1;i<=82;i++){el.value=i;el.dispatchEvent(new Event('input'))}}""")
    t.wait_for_timeout(450)
    assert ev("q('input[type=range]').value==='82'")
    drain()
    assert [p['intensity'] for k,p in requests if 'intensity' in p]==['82']
    assert ev('raw.intensity===82')
    mock(delay=0)
    for selector,expected in [('first',72),('last',82)]:
        click('#pads button:'+selector+'-child')
        t.wait_for_timeout(270)
        drain()
        assert ev('S.intensity')==expected
    t.mouse.move(175,195)
    t.mouse.down()
    t.mouse.move(177,235,steps=5)
    t.mouse.up()
    t.wait_for_timeout(300)
    drain()
    assert ev('S.intensity<82')
    ev("go('mix')")
    ev('changeMix(2,37.5)')
    t.wait_for_timeout(280)
    drain()
    assert ev('S.mix[2]===37.5&&Math.abs(S.mix.reduce((a,b)=>a+b)-100)<.01')
    click('#ink')
    t.wait_for_timeout(300)
    drain()
    click('#ratios .soft')
    t.wait_for_timeout(300)
    drain()
    assert ev('S.mix.join()==="25,25,25,25"&&S.scene===-1')
    ev("go('scenes')")
    params=post('playTrip()',scene=0,power=1)
    assert list(params)==['scene','power'] and ev("page==='home'&&S.scene===0")
    ev("go('light')")
    for i in range(16):
        post(f'!#effects button:nth-child({i+1})',ledfx=i,led=1)
        assert ev('S.led.fx')==i
    # Der 17. Effekt beleuchtet immer nur die aktive Flasche.
    post('!#effects button:last-child',ledfx=16,led=1)
    assert ev('S.led.fx===16 && FX[16]==="Duftplätze"')
    post('lockAroma()',alock=1)
    assert ev('fxRender(0).flat().every(v=>v===0)')
    click('#slotLights button')
    assert ev('assigned(0)')==[17,18]
    click('#ledMap .row:first-child .line')
    states('led-groups')
    click('#ledGrid button:nth-child(18)')
    assert post('!#tryGroup')=={'ledcheck':'0:18'}
    assert ev('fxRender(0).filter(c=>c.some(Boolean)).length===1 && raw.led.groups[0].length===2')
    click('#ledGrid button:nth-child(19)')
    assert ev('$("tryGroup").disabled && $("saveGroup").disabled')
    click('#ledFoot .spread button')
    assert ev('assigned(0)')==[17,18]
    for i in range(4):
        k='ledgroup'+str(i+1)
        row=f'#ledMap .row:nth-child({i+1}) '
        click(row+'.line')
        if i:
            click(f'#ledGrid button:nth-child({i+1})')
        value=['17,18','1,24','2,30','3,36'][i]
        assert post('!#saveGroup')=={k:value}
        assert ev('raw.led.groups')[i]==list(map(int,value.split(',')))
        assert post('!'+row+'.soft')=={'ledcheck':str(i)+':'+value}
        assert ev('S.alock&&S.active===-1&&S.test===-1&&probeSlot')==i
        assert ev('fxRender(0).filter(c=>c.some(Boolean)).length===2')
    states('positions')
    ev('dismiss()')
    wait('probeSlot===-1')
    assert ev('fxRender(0).flat().every(v=>v===0)')
    assert ev("""()=>{
        const old=clone(S);
        try{
          for(const dir of [0,1])for(let i=0;i<4;i++){
            S.active=i;S.alock=false;S.led.start=3;S.led.dir=dir;
            const frame=fxRender(0),indices=assigned(i).map(p=>((dir?47-p:p)+3)%48);
            if(frame.filter(c=>c.some(Boolean)).length!==2||indices.some(j=>frame[j].join()!==hexToRgb(S.ch[i].color).join()))return false
          }
          S.power=false;return fxRender(0).flat().every(v=>v===0)
        }finally{S=old}
    }""")
    states('slot-effect')
    post('lockAroma()',alock=0)
    post('!#effects button:nth-child(16)',ledfx=15,led=1)
    print('Duftplätze, Zuordnung, Richtung, Lichttest ohne Nebel OK',flush=True)
    post('!#modes button:nth-child(2)',ledauto=1)
    post('!#modes button:first-child',ledcolor='FFE2A8')
    for selector,color,k in [('#color','#00abef','ledcolor'),('#second','#fa8321','ledc2')]:
        fill(selector,color)
        t.wait_for_timeout(260)
        drain()
        assert requests[-1][1][k]==color[1:].upper()
    for k in ['led','logo','leddir','ledfade']:
        post('!button[data-key='+k+']',**{k:int(ev("q('[data-key="+k+"]').getAttribute('aria-checked')!=='true'"))})
    for fn,keys in [('',['ledbri','logobri','ledspd','ledstart']),('dosing()',['cycle','maxduty','fan','fanover']),('touch()',['touchth','ledn'])]:
        if fn:
            ev(fn)
        for k in keys:
            ev("""k=>{let e=q('input[data-key='+k+']');e.value=34;e.dispatchEvent(new Event('input'))}""",k)
            t.wait_for_timeout(260)
            drain()
            assert requests[-1][1]=={k:'34'},k
            assert ev("q('input[data-key="+k+"]').value")=='34'
        if fn=='dosing()':
            assert not t.locator('[data-key=quiet]').count()
            post('![data-key=fanen]',fanen=0)
            fill('[name=fanhz]','200')
            post('!.settings button',fanhz=200)
        if fn=='touch()':
            post('![data-key=statusled]',statusled=1)
        ev('dismiss()')
    print('Bedienung, Licht und Warteschlange OK', flush=True)
    ev("go('clock');editPlan()")
    fill('[name=start]','22:50')
    fill('[name=end]','01:30')
    t.select_option('[name=scene]','0')
    post('!#planForm button.primary','sched')
    assert ev('plans().at(-1).start')=='22:50'
    post('!#agenda .line:last-child .switch','sched')
    assert not ev('plans().at(-1).on')
    ev('editPlan(2)')
    fill('[name=intensity]','75')
    post('!#planForm button.primary','sched')
    assert ev('plans().at(-1).intensity')==75
    ev('editPlan(2)')
    post('!#remove','sched')
    assert ev('plans().length')==2
    for name in ['Grüße <b>Öl</b>','Wald']:
        ev('editScene()')
        fill('#editor [name=name]',name)
        post('!#editor button','scenes')
        ev('dismiss()')
    ev('shareScene(scenes().length-2)')
    code=t.input_value('#code')
    assert code.startswith('VALORA1:')
    ev("dismiss();importRecipe()")
    fill('#code','VALORA1:broken')
    click('#sheet .primary')
    assert 'ungültig' in t.inner_text('#alert')
    fill('#code',code)
    click('#sheet .primary')
    assert t.input_value('#editor [name=name]')=='Grüße <b>Öl</b>'
    fill('#editor [name=name]','<i>Äther</i>')
    post('!#editor button','scenes')
    assert t.locator('#sheet i,#sheet b').count()==0
    ev("dismiss();editPlan()")
    t.select_option('[name=scene]',str(ev('scenes().length-2')))
    post('!#planForm button.primary','sched')
    # Den zweiten Teil einer Änderung einmal unterbrechen. Der nächste Poll
    # muss die Zuordnung wiederherstellen, auch wenn der erste POST schon ankam.
    t.route('**/api/scenes', lambda route: route.fulfill(status=503, json={'offline':True}),times=1)
    ev('move(scenes().length-2,-1)')
    assert ev('!!repair && !plans().at(-1).on')
    ev("poll()")
    drain()
    assert ev('!repair && plans().at(-1).on')
    assert ev('planName(plans().at(-1))')=='Wald'
    ev('move(scenes().length-2,0)')
    assert ev('planName(plans().at(-1))')=='Wald'
    ev('editScene(scenes().length-2)')
    fill('#editor [name=name]','Wäldchen')
    post('!#editor button','scenes')
    assert ev('planName(plans().at(-1))')=='Wäldchen'
    while ev('scenes().length<16'):
        ev('editScene()')
        fill('#editor [name=name]','Duft '+str(ev('scenes().length')))
        post('!#editor button','scenes')
    ev('importRecipe()')
    fill('#code',code)
    click('#sheet .primary')
    assert '16' in t.inner_text('#alert')
    ev('dismiss();slot(3);scents(3,false)')
    post('![data-scent=vanilla]','channel',ch=3,scent='vanilla')
    assert ev("planName(plans().at(-1))==='Wäldchen' && planName(plans()[0])==='Morning Breeze'")
    assert ev('!plans()[1].on&&plans()[1].scene===-1')
    ev("dismiss();go('device');slot(0);scents(0,true)")
    post('![data-scent=rose]','nfc/learn',ch=0,scent='rose')
    post('!#unlearn','nfc/learn',ch=0,scent='')
    ev('slot(1)')
    fill('.settings [name=name]','Meer')
    ev("poll()")
    drain()
    assert t.input_value('.settings [name=name]')=='Meer'
    post('!.settings button','channel',ch=1,name='Meer')
    post('refill(1)','refill',ch=1)
    assert ev('S.ch[1].level>99')
    print('Szenen, Zeitpläne, Rezepte und NFC OK', flush=True)
    post('lockAroma()',alock=1)
    post('test(2,1,1)','test',ch=2,sec=1,solo=1)
    post('lockAroma()',alock=0)
    assert 'trocken' in dialogs[-1]
    ev('tests()')
    for i in range(4):
        post(f'test({i},5,1)','test',ch=i,sec=5,solo=1)
        assert 'trocken' in dialogs[-1] and ev('S.test')==i
    post("api('test',{ch:-1})",'test',ch=-1)
    post('fanTest(20)','fantest',pct=20,sec=20)
    assert ev('S.fanOut')==20
    post('!#sheet .stop','stopall')
    assert ev('S.fanTest===0&&S.test===-1')
    for sec in (5,30):
        post(f'test(1,{sec})','test',ch=1,sec=sec,solo=0)
    post('stopAll()','stopall')
    ev('dismiss();calibrate(2)')
    fill('[name=weight]','10.00')
    post('!.settings button','test',ch=2,sec=300,solo=0)
    ev("api('stopall').then(()=>{})")
    drain()
    ev('dismiss();calibrate(2)')
    fill('[name=weight]','10.00')
    t.select_option('[name=duration]','600')
    post('!.settings button','test',ch=2,sec=600,solo=0)
    mock(advance=601000)
    ev('cal.end=Date.now()-1;poll()')
    drain()
    fill('[name=after]','9.70')
    post('!.settings button','channel',ch=2,flow=2)
    assert ev('S.ch[2].flow===2')
    ev('dismiss();identity()')
    fill('[name=room]','Küche')
    post('!.settings button',room='Küche')
    ev('firmware()')
    fill('[name=old]',secret)
    fill('[name=pw]',secrets.token_hex(8))
    post('!.settings button')
    assert 'geändert' in t.inner_text('#alert')
    ev("dismiss();go('home')")
    mock(fail=True)
    ev('poll()')
    drain()
    assert ev('offline&&!demo')
    states('offline')
    mock(fail=False)
    wait('!offline')
    ev('firmware()')
    post('!#check','update/check')
    wait('S.upd.state==="available"',timeout=20000)
    states('available')
    post('!#install','update/install')
    states('update')
    t.wait_for_timeout(9000)
    wait("S?.fw==='9.0.0'&&!offline&&!demo")
    ev('mqtt()')
    result=post('!.settings button','mqtt')
    assert set(result)=={'en','host','port','user','pass'} and result['pass']=='********'
    wait('!rebooting&&!offline')
    post('restart()','restart')
    wait('!rebooting&&!offline')
    mock(state={'ap':True})
    reload()
    assert ev("page==='setup'")
    states('setup')
    fill('[name=host]','rose')
    result=post('!.settings button','wifi',host='rose')
    assert set(result)=={'ssid','pass','ssid2','pass2','host'} and 'http://rose.local' in t.inner_text('main')
    assert 'Zum Home-Bildschirm' in t.inner_text('main')
    wait('!rebooting&&!offline')
    reload()
    ev('rooms()')
    fill('[name=host]',url)
    click('.settings button')
    wait('curDev===1&&!!S')
    ev('rooms()')
    click('#sheet .danger')
    wait('curDev===0&&devices.length===1&&!!S')
    mock(fail=True)
    reload()
    assert ev('demo')
    states('demo')
    ev('set({power:0})')
    assert not ev('S.power')
    t.evaluate('()=>{Object.defineProperty(document,"hidden",{value:true,configurable:true});document.dispatchEvent(new Event("visibilitychange"))}')
    drain()
    before = ev('S.uptime')
    t.wait_for_timeout(2150)
    assert ev('S.uptime')==before
    assert not external,external
    drain()
    print('Tests, Update, Neustart, Offline, WLAN, Gerätewechsel und Demo OK')
    browser.close()


try:
    with sync_playwright() as pw:
        run(pw)
finally:
    proc.terminate()
    proc.wait()
