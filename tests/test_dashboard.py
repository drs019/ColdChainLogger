"""Tests of the dashboard page in a browser. The page is served by the simulated logger, so
every tap goes through the real firmware. Started by run_tests.sh.
Usage: test_dashboard.py SIMULATOR [PICTURE.png]   (the picture is Figure 8 of the report)"""
import csv, os, subprocess, sys
from datetime import datetime, timezone
from urllib.parse import urlsplit
from playwright.sync_api import sync_playwright

HERE = os.path.dirname(os.path.abspath(__file__))
T0 = 1797474600                    # 17 December 2026, 08:00 IST
sim = subprocess.Popen([sys.argv[1]], stdin=subprocess.PIPE, stdout=subprocess.PIPE)
passed = failed = 0
connected = True
answers = []                       # what is typed into the next prompts


def tell(line):
    sim.stdin.write((line + '\n').encode()); sim.stdin.flush()
    code, size = map(int, sim.stdout.readline().split())
    return code, sim.stdout.read(size)


def check(what, ok, seen=''):
    global passed, failed
    print('  %s  %s%s' % ('pass' if ok else 'FAIL', what, '' if ok else '   saw: %r' % (seen,)))
    passed += bool(ok); failed += not ok


def serve(route):
    u = urlsplit(route.request.url)
    if not connected:
        return route.abort()
    code, body = tell('%s %s %s' % (route.request.method, u.path, u.query))
    kind = {'/': 'text/html', '/download': 'text/csv'}.get(u.path, 'application/json')
    route.fulfill(status=code, body=body, content_type=kind)


def refresh(page):
    page.clock.set_fixed_time(datetime.fromtimestamp(int(tell('now')[1]), timezone.utc))
    page.evaluate('fetchStatus().then(fetchDataAndDraw)')
    page.wait_for_timeout(120)


def text(page, name):
    return page.inner_text('#' + name)


def tap(page, name, *typed):
    answers[:] = list(typed)
    page.click('#' + name); page.wait_for_timeout(150); refresh(page)


def fresh(page):
    tell('new'); page.clock.set_fixed_time(datetime.fromtimestamp(T0, timezone.utc))
    page.goto('http://192.168.4.1/'); page.wait_for_timeout(200)


with sync_playwright() as p:
    browser = p.chromium.launch()
    context = browser.new_context(viewport={'width': 412, 'height': 1164}, device_scale_factor=3,
                                  locale='en-IN', timezone_id='Asia/Kolkata', accept_downloads=True)
    page = context.new_page()
    errors = []
    page.on('pageerror', lambda e: errors.append(str(e)))
    page.on('dialog', lambda d: d.accept(answers.pop(0)) if answers else d.dismiss())
    page.route('**/*', serve)

    print('\nDashboard')
    fresh(page)
    check('starts as "Not deployed"', text(page, 'statusText') == 'Not deployed', text(page, 'statusText'))
    check('Deploy can be tapped, End cannot', page.is_enabled('#deployBtn') and page.is_disabled('#endBtn'))
    tap(page, 'deployBtn', 'nope')
    check('a wrong password is reported', text(page, 'notice') == 'Wrong password.', text(page, 'notice'))
    tap(page, 'deployBtn', 'cold1234'); tell('run 120000'); refresh(page)
    check('after Deploy: "Deployed, temperature normal"', text(page, 'statusText') == 'Deployed, temperature normal', text(page, 'statusText'))
    check('the reading has two decimals, as in the log', text(page, 'latestReading') == '5.00 C', text(page, 'latestReading'))
    check('the safe range is shown', text(page, 'rangeBadge') == 'Safe range: 2.0 to 8.0 C', text(page, 'rangeBadge'))
    check('product and calibration are locked', page.is_disabled('#productSelect') and page.is_disabled('#calBtn'))
    check('no Silence button without an alarm', not page.is_visible('#silenceBtn'))
    check('no periods yet', text(page, 'periods') == 'None since Deploy.', text(page, 'periods'))
    tell('raw 15'); tell('run 60000'); refresh(page)
    check('out of range: alert', text(page, 'statusText') == 'ALERT: Temperature out of range', text(page, 'statusText'))
    check('and the Silence button', page.is_visible('#silenceBtn'))
    check('the open period is listed', text(page, 'periods').endswith('to now: highest 14.80 C (1 reading)'), text(page, 'periods'))
    tap(page, 'silenceBtn')
    check('silenced: the button goes, the alert stays', not page.is_visible('#silenceBtn') and text(page, 'statusText').startswith('ALERT'))
    tell('raw 5.2'); tell('run 60000'); refresh(page)
    check('recovered: normal again', text(page, 'statusText') == 'Deployed, temperature normal')
    check('the summary has lowest, highest and the count', 'lowest 5.00 C, highest 14.80 C, 1 out of range' in text(page, 'summary'), text(page, 'summary'))

    tell('card out'); tell('run 60000'); refresh(page)
    check('SD card out: warning', text(page, 'warning').startswith('Warning: SD card error'), text(page, 'warning'))
    tap(page, 'silenceBtn'); tell('raw 15'); tell('run 60000'); refresh(page)
    check('SD card alarm silenced, then too warm: the Silence button is back', page.is_visible('#silenceBtn'))
    tell('clock out'); tell('run 60000'); refresh(page)
    check('SD card and clock both out: both warnings', 'SD card error' in text(page, 'warning') and 'clock (RTC) not found. Readings are saved with a time of 0.' in text(page, 'warning'), text(page, 'warning'))
    check('a reading without a time says so', text(page, 'latestTime') == 'Last reading: time not set', text(page, 'latestTime'))
    tell('card in'); tell('clock in'); tell('raw 5.2'); tell('run 60000'); refresh(page)
    check('both back: no warning', text(page, 'warning') == '', text(page, 'warning'))
    tell('card full'); tell('run 60000'); refresh(page)
    check('a card that loses the data: warning', text(page, 'warning').startswith('Warning: SD card error'), text(page, 'warning'))
    tell('card ok'); tell('run 60000')
    tell('raw -127'); tell('run 60000'); refresh(page)
    check('sensor out: "-- C" and the last good reading', text(page, 'latestReading') == '-- C' and text(page, 'latestTime').startswith('Last good reading: 5.00 C'), text(page, 'latestTime'))
    tell('raw 15'); tell('run 60000'); tell('clock out'); tell('run 60000'); tell('raw 5.2'); tell('clock in'); tell('run 60000'); refresh(page)
    check('a period that ends while the clock is out says so', 'to (time not set): highest 14.80 C' in text(page, 'periods').split('\n')[0], text(page, 'periods'))
    with page.expect_download() as d:
        page.click('#downloadLink')
    check('the download has the name of the log file', d.value.suggested_filename == 'log0001.csv', d.value.suggested_filename)
    connected = False; page.evaluate('fetchStatus()'); page.wait_for_timeout(100)
    check('contact lost: says so', text(page, 'statusText') == 'Connection to logger lost')
    connected = True

    fresh(page)
    answers[:] = ['cold1234']; page.select_option('#productSelect', '1'); page.wait_for_timeout(150)
    tell('raw 4.25'); tap(page, 'deployBtn'); tell('run 60000'); refresh(page)
    check('Milk at 4.05 C: the number shown is outside the range shown',
          text(page, 'latestReading') == '4.05 C' and text(page, 'rangeBadge') == 'Safe range: 0.0 to 4.0 C' and text(page, 'statusText').startswith('ALERT'), text(page, 'latestReading'))
    tap(page, 'endBtn')
    page.select_option('#productSelect', '0'); page.wait_for_timeout(150); refresh(page)
    check('ended, then Medicine chosen: the old readings keep the Milk range',
          text(page, 'rangeBadge') == 'Safe range of these readings (Milk): 0.0 to 4.0 C', text(page, 'rangeBadge'))
    check('and the list keeps their highest temperature', 'highest 4.05 C (2 readings)' in text(page, 'periods') or 'highest 4.05 C (1 reading)' in text(page, 'periods'), text(page, 'periods'))
    check('and the graph their safe range', page.evaluate('[tempMin, tempMax]') == [0, 4])
    tap(page, 'calBtn', '0.3')
    check('the calibration can be changed between deployments', text(page, 'calValue') == '+0.3 C', text(page, 'calValue'))
    tap(page, 'calBtn', '5')
    check('one that is too large is refused', text(page, 'notice') == 'Enter a number from -2.0 to 2.0.', text(page, 'notice'))
    tell('raw 5.2'); tap(page, 'deployBtn'); refresh(page)
    check('the next deployment uses the new product', text(page, 'rangeBadge') == 'Safe range: 2.0 to 8.0 C', text(page, 'rangeBadge'))
    for width in (320, 412, 1280):
        page.set_viewport_size({'width': width, 'height': 900})
        page.wait_for_timeout(100)
        check('nothing runs off the side at %d pixels' % width, page.evaluate('document.documentElement.scrollWidth <= innerWidth'))
    page.set_viewport_size({'width': 412, 'height': 1164})
    check('no script errors', not errors, errors)

    if len(sys.argv) > 2:              # the 24-hour run up to 14:45, three minutes into the excursion
        rows = [r for r in csv.DictReader(open(os.path.join(HERE, '..', 'simulated_24h_log.csv'))) if r['local_time'] <= '2026-12-17 14:45:00']
        raw = lambda r: 'raw %.4f' % (round((float(r['temp_c']) + 0.2) * 16) / 16)
        fresh(page); tell('time %d' % T0); tell(raw(rows[0])); tap(page, 'deployBtn', 'cold1234')
        tell('run 1000')
        for r in rows[1:]:
            tell(raw(r)); tell('run 60000')
        refresh(page); page.wait_for_timeout(300)
        page.screenshot(path=sys.argv[2], full_page=True)
        print('  picture:', text(page, 'summary'), '|', text(page, 'latestTime'))
    browser.close()
sim.stdin.close()
print('\nDashboard: %d checks passed, %d failed' % (passed, failed))
sys.exit(1 if failed else 0)
