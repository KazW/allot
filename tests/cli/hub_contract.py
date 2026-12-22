"""Live OpenAPI 3.1 checks for the sandbox started by hub-contract.sh."""

from http.client import HTTPConnection, HTTPSConnection
import json
from pathlib import Path
import sqlite3
import ssl
import sys
import time
from urllib.parse import urlsplit

from jsonschema import Draft202012Validator, FormatChecker
from openapi_spec_validator import validate
import yaml


sandbox = Path(sys.argv[1])
plain, secure = (urlsplit(url).netloc for url in sys.argv[2:])
context = ssl.create_default_context(cafile=sandbox / 'ca.crt')
context.load_cert_chain(sandbox / 'client.crt', sandbox / 'client.key')
token = (sandbox / 'token').read_text().strip()
spec = yaml.safe_load((Path(__file__).resolve().parents[2] / 'docs/hub-api.yaml').read_text())
validate(spec)
covered = set()


def check(schema, data):
    # Keep local JSON pointers rooted at the document's components.
    root = {'components': spec['components'], 'allOf': [schema]}
    Draft202012Validator(root, format_checker=FormatChecker()).validate(data)


def call(target, expected=200, body=None, auth='key'):
    method = 'get' if body is None else 'post'
    path = urlsplit(target).path
    operation = spec['paths'][path][method]
    headers = {}
    if auth == 'key':
        headers['Authorization'] = 'Bearer ' + token
    if body is not None:
        headers['Content-Type'] = 'application/json'
        if expected == 200:
            check(operation['requestBody']['content']['application/json']['schema'], body)
        body = json.dumps(body).encode()

    conn = (HTTPSConnection(secure, context=context, timeout=15) if auth == 'cert'
            else HTTPConnection(plain, timeout=15))
    try:
        conn.request(method.upper(), target, body, headers)
        response = conn.getresponse()
        raw = response.read().decode()
    finally:
        conn.close()
    if response.status != expected:
        raise AssertionError(f'{method} {target}: expected {expected}, got {response.status}: {raw[:200]}')
    description = operation['responses'][str(response.status)]
    if '$ref' in description:
        description = spec['components']['responses'][description['$ref'].split('/')[-1]]
    media = response.headers.get_content_type()
    schema = description['content'][media]['schema']
    data = json.loads(raw) if media == 'application/json' else raw
    check(schema, data)
    if expected == 200:
        covered.add((path, method))
    return data


call('/v1/health', auth=None)
call('/v1/pools')  # No recommendation yet.
for route in ('/v1/pools', '/v1/status', '/v1/budget', '/v1/ingest', '/v1/select'):
    payload = {} if route in ('/v1/ingest', '/v1/select') else None
    call(route, 401, payload, auth=None)
    call(route, 403, payload, auth='cert')

now = int(time.time() * 1000)
plan = dict(provider='claude', account='fixture')
reading = dict(**plan, ts=now, source='line', window='weekly', percent=42, resetsAt=now + 86400000)
batch = dict(machine='fixture', messages=[dict(**plan, id='1', ts=now, project='sample',
                                              session='s', model='m', input=10, output=20)],
             readings=[reading, dict(reading, account='reset', ts=now - 86400000, resetsAt=now - 1000)])
call('/v1/ingest', body=batch)
call('/v1/ingest', body=batch)
call('/v1/ingest', 400, {})
call('/v1/ingest', 400, {'messages': None})
call('/v1/ingest', 413, {'machine': 'x' * (16 * 1024 * 1024)})
pools = call('/v1/pools')['pools']
reset = next(pool for pool in pools if pool['account'] == 'reset')
assert reset['fresh'] and not reset['stale'] and reset['windows'][0]['percent'] == 0

query = '?provider=claude&account=fixture'
for route in ('/v1/status', '/v1/budget'):
    call(route, 400)
    call(route + '?provider=unknown&account=fixture', 404)
    call(route + '?provider=claude&account=missing', 404)
report = call('/v1/status' + query)
assert report['projects'] and report['machines']
for window in report['windows']:
    assert window['id'] in report
    if window['primary']:
        assert window['id'] + 'ByModel' in report['projects'][0]
call('/v1/budget' + query + '&priority=invalid', 400)
call('/v1/budget' + query + '&project=sample&group=any&priority=high')
call('/v1/budget' + query)

# Accounts whose plan reports no percentages: one with usage, one at its limit.
chatgpt = dict(provider='openai-chatgpt', account='idle')
capped = dict(chatgpt, account='capped')
limit = dict(**capped, ts=now, retryAt=now + 3600000, session='s', model='m', code='usage_limit_reached')
counts = call('/v1/ingest', body=dict(machine='fixture', limits=[limit, limit],
                                      messages=[dict(**chatgpt, id='g', ts=now, project='sample', input=5),
                                                dict(**capped, id='h', ts=now, project='sample', input=5)]))
assert (counts['limits'], counts['duplicates'], counts['refused']) == (1, 1, 0)
assert call('/v1/ingest', body=dict(machine='stranger', limits=[limit]))['refused'] == 1
call('/v1/ingest', 400, dict(machine='fixture', limits={}))
pools = {pool['account']: pool for pool in call('/v1/pools')['pools'] if pool['provider'] == 'openai-chatgpt'}
assert pools['capped']['limited'] and pools['capped']['headroom'] == 0 and pools['capped']['retryAt'] == now + 5 * 3600000
# A known plan reset is used as it is, sooner than the default hold.
call('/v1/ingest', body=dict(machine='fixture', limits=[dict(limit, ts=now + 1, resetsAt=now + 7200000)]))
reset = next(p for p in call('/v1/pools')['pools'] if p['account'] == 'capped')
assert reset['limited'] and reset['retryAt'] == now + 7200000
assert not pools['idle']['limited'] and pools['idle']['headroom'] is None and pools['idle']['retryAt'] is None
assert call('/v1/status?provider=openai-chatgpt&account=capped')['pool']['limited']
assert not call('/v1/budget?provider=openai-chatgpt&account=capped&priority=critical')['allow']
assert call('/v1/budget?provider=openai-chatgpt&account=idle')['allow']
chosen = call('/v1/select', body={'candidates': [dict(id='x', **capped), dict(id='y', **chatgpt)]})
assert chosen['selected']['id'] == 'y'

assert not any(window['estimated'] for pool in pools.values() for window in pool['windows'])

candidate = dict(id='a', allot=plan)
held = call('/v1/select', body={'candidates': [candidate]})
assert held['selected'] is None and not held['allow']
call('/v1/select', body=dict(priority='high', strategy='balance', avoid_cold_start=None,
                             candidates=[candidate, dict(id='b', **plan, tier='api'),
                                         dict(id='c', provider='unknown', account='unknown')]))
call('/v1/select', 400, {'candidates': []})
call('/v1/select', 400, {'candidates': [{'id': 'bad'}]})
call('/v1/select', 413, {'project': 'x' * (1024 * 1024)})
assert 'allot_hub_pool_fresh{' not in call('/metrics', auth=None)
assert 'allot_hub_pool_fresh{' in call('/metrics')
# The certificate has no policy that lets it read.
assert 'allot_hub_pool_fresh{' not in call('/metrics', auth='cert')

# Simulate missing storage only after the normal calls, in the disposable DB.
with sqlite3.connect(sandbox / 'hub.db') as db:
    db.execute('ALTER TABLE settings RENAME TO missing_settings')
    db.execute('ALTER TABLE machines RENAME TO missing_machines')
call('/v1/health', 503, auth=None)
call('/v1/status' + query, 503)
call('/v1/budget' + query, 503)
call('/v1/select', 503, {'candidates': [candidate]})
call('/v1/ingest', 503, batch)

assert covered == {(path, method) for path, methods in spec['paths'].items() for method in methods}
