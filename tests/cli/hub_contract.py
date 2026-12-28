"""Live OpenAPI 3.1 and Proto checks for the sandbox started by hub-contract.sh."""

from http.client import HTTPConnection, HTTPSConnection
import json
from pathlib import Path
import sqlite3
import ssl
import sys
import time
from urllib.parse import urlsplit

from jsonschema import Draft202012Validator, FormatChecker, ValidationError
from openapi_spec_validator import validate
import yaml

import hub_proto

sandbox = Path(sys.argv[1])
plain, secure = (urlsplit(url).netloc for url in sys.argv[2:])
context = ssl.create_default_context(cafile=sandbox / 'ca.crt')
context.load_cert_chain(sandbox / 'client.crt', sandbox / 'client.key')
token = (sandbox / 'token').read_text().strip()
repo = Path(__file__).resolve().parents[2]
spec = yaml.safe_load((repo / 'docs/hub-api.yaml').read_text())
validate(spec)
covered = set()
proto = hub_proto.load(sandbox)


def refuses(check, *args):
    try:
        check(*args)
    except (AssertionError, hub_proto.json_format.ParseError):
        return
    raise AssertionError(f'{check.__name__} accepted {args}')


# The routes in the source, not only the documented ones, so that none is missed.
served = set()
for file in sorted((repo / 'src').rglob('*.cpp')):
    served |= hub_proto.routes(file.read_text())
hub_proto.check_routes(served)
assert served == {(path, method) for path, methods in spec['paths'].items() for method in methods}
# Each check refuses what it is there for.
refuses(hub_proto.check_routes, served | {('/v1/new', 'get')})
refuses(hub_proto.routes, 'm_server.route(path, QHttpServerRequest::Method::Get, handler);')
refuses(hub_proto.parse, proto['QuotaError'], {'ok': False, 'error': 'x', 'code': 1})
refuses(hub_proto.parse, proto['ListPoolsResponse'], {'at': 'today'})
hub_proto.parse_report(proto, {'windowReports': {}, 'projects': [], 'weekly': {}})
refuses(hub_proto.parse_report, proto, {'windowReports': {'weekly': {'new': 1}}, 'projects': []})
refuses(hub_proto.parse_report, proto, {'windowReports': {}, 'projects': [{'windowUsage': {'weekly': {'new': 1}}}]})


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
    if expected != 200:
        hub_proto.parse(proto['QuotaError'], data)
    elif (path, method) in hub_proto.TYPED:
        hub_proto.parse_answer(proto, (path, method), data)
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
    assert report['windowReports'][window['id']] == report[window['id']]
    for project in report['projects']:
        assert project['windowUsage'][window['id']] == project[window['id']]
    if window['primary']:
        assert window['id'] + 'ByModel' in report['projects'][0]
assert len(report['windowReports']) == len(report['windows']) > 0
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
# One batch can mix runs, and records nobody attributed. The attribution is on
# each record, never on the request, and doesn't make a resent record a new one.
runs = [dict(agentId='agt_1', runtime='adjutant-native', flowTeamId='tm_1', flowProjectId='prj_1', flowInstanceId='ins_1',
             flowWorkItemId=f'wi_{n}', flowWorkerRunId=f'run_{n}', turnId=f'turn_{n}') for n in (1, 2)]
message = dict(**plan, ts=now, project='mixed', input=1)
mixed = dict(machine='fixture',
             messages=[dict(message, id='old'), dict(message, id='run1', attribution=runs[0]),
                       dict(message, id='run2', attribution=runs[1]),
                       dict(message, id='acp', attribution=dict(runtime='adjutant-acp', flowWorkerRunId='run_3'))],
             limits=[dict(limit, ts=now - 2), dict(limit, ts=now - 1, attribution=runs[1])])
push = hub_proto.parse(proto['IngestRequest'], mixed)
assert [m.attribution.flow_worker_run_id for m in push.messages] == ['', 'run_1', 'run_2', 'run_3']
assert [m.HasField('attribution') for m in push.messages] == [False, True, True, True]
assert [item.attribution.turn_id for item in push.limits] == ['', 'turn_2']
counts = call('/v1/ingest', body=mixed)
assert (counts['messages'], counts['limits'], counts['duplicates'], counts['refused']) == (4, 2, 0, 0)
bare = {**mixed, **{key: [{k: v for k, v in item.items() if k != 'attribution'} for item in mixed[key]]
                    for key in ('messages', 'limits')}}
for again in (mixed, bare):
    assert call('/v1/ingest', body=again)['duplicates'] == 6
refuses(hub_proto.parse, proto['IngestRequest'], dict(mixed, attribution=runs[0]))
batch_schema = {'$ref': '#/components/schemas/Batch'}
try:
    check(batch_schema, dict(mixed, messages=[dict(message, id='bad', attribution=dict(agentId=1))]))
except ValidationError:
    pass
else:
    raise AssertionError('the contract takes an attribution that is no text')
# The same as a ProtoJSON writer sends it: int64 as strings, Proto's field names.
whole = dict(agent_id='agt_1', runtime='adjutant-native', flow_team_id='tm_1', flow_project_id='prj_1',
             flow_instance_id='ins_1', flow_work_item_id='wi_1', flow_worker_run_id='run_1', turn_id='turn_1')
fixture = dict(
    machine='fixture',
    messages=[dict(**plan, id='proto', ts=str(now), project='proto', session='s', model='m', family='f',
                   input='5', output='7', cw5m='1', cw1h='2', cr='3', attribution=whole)],
    readings=[dict(plan, account='proto', ts=str(now), source='line', window='weekly', percent=1,
                   resets_at=str(now + 86400000), session='s')],
    limits=[dict(capped, ts=str(now + 2), retry_at=str(now + 60000), resets_at=str(now + 10800000),
                 session='s', model='m', code='usage_limit_reached', attribution=whole)])
push = hub_proto.parse(proto['IngestRequest'], fixture)
assert hub_proto.json_format.MessageToDict(push, preserving_proto_field_name=True) == fixture
# A field added to the request needs a value here.
assert hub_proto.fields_set(push) == hub_proto.fields_of(proto['IngestRequest'].DESCRIPTOR)
counts = call('/v1/ingest', body=fixture)
assert (counts['messages'], counts['readings'], counts['limits'], counts['refused']) == (1, 1, 1, 0)
pushed = {pool['account']: pool for pool in call('/v1/pools')['pools']}
assert pushed['proto']['windows'][0]['resetsAt'] == now + 86400000
assert pushed['capped']['retryAt'] == now + 10800000
project = next(p for p in call('/v1/status' + query)['projects'] if p['name'] == 'proto')
assert project['allTime']['total'] == 18, project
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

# A generated ProtoJSON writer leaves default values out, and its answer is that
# of the same question with everything written. avoid_cold_start chooses between
# an account whose windows start with the next response and a running one.
idle, running = (dict(provider='agy', account=name) for name in ('idle', 'running'))
call('/v1/ingest', body=dict(machine='fixture', readings=[
    dict(reading, **{**where, 'window': window, 'percent': 5, 'ts': now - ago, 'resetsAt': now - ago + 7200000})
    for where, ago in ((idle, 86400000), (running, 0))
    for window in ('agy.gemini.weekly', 'agy.other.weekly')]))
defaults = dict(project='', priority='normal', strategy='drain_soonest_reset', avoid_cold_start=None)
pair = [dict(id='idle', tier='subscription', allot=dict(idle, group='')),
        dict(id='running', tier='subscription', allot=dict(running, group=''))]
bare = [dict(id='idle', allot=idle), dict(id='running', allot=running)]
full = dict(project='sample', priority='high', strategy='balance',
            candidates=[dict(id='a', tier='api', allot=dict(plan, group='any'))])
written = set()
for today, fixture, chosen in (
        (dict(defaults, candidates=pair), dict(candidates=bare), 'running'),
        (dict(defaults, strategy='sequential', candidates=pair), dict(strategy='sequential', candidates=bare), 'idle'),
        # Not the strategy's own default, so the hub has to read the key.
        (dict(defaults, strategy='sequential', avoid_cold_start=True, candidates=pair),
         dict(strategy='sequential', avoid_cold_start=True, candidates=bare), 'running'),
        # An optional false is written, not left out.
        (dict(defaults, avoid_cold_start=False, candidates=pair),
         dict(avoid_cold_start=False, candidates=bare), 'running'),
        (full, full, 'a')):
    question = hub_proto.parse(proto['SelectAccountRequest'], fixture)
    assert hub_proto.json_format.MessageToDict(question) == fixture
    written |= hub_proto.fields_set(question)
    answer = call('/v1/select', body=fixture)
    assert answer == call('/v1/select', body=today)
    assert answer['selected']['id'] == chosen, answer
# A field added to the request needs a fixture here (an int64 is written as a string).
assert written == hub_proto.fields_of(proto['SelectAccountRequest'].DESCRIPTOR)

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
