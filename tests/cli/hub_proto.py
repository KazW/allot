"""The hub's JSON against WorkFort's shared schema, workfort.allot.v1.

Other services call the hub with bindings generated from quota.proto and
hub_api.proto. The hub is C++ without them, so its bodies are checked against
the schema here instead. proto/ holds those files as Work-Fort/Proto released
them: to move to a newer release, copy both from its tag and change PROTO_TAG
and PROTO_BLOBS.
"""

import hashlib
from pathlib import Path
import re

from google.protobuf import descriptor_pb2, descriptor_pool, json_format, message_factory
from grpc_tools import protoc

HERE = Path(__file__).resolve().parent
PROTO_TAG = 'v0.111.0'
# Each file's blob: `git rev-parse <tag>:proto/<file>` in Work-Fort/Proto.
PROTO_BLOBS = {
    'workfort/allot/v1/quota.proto': '74af9b17f42e9ab45e3426fac5d36122708f14ce',
    'workfort/allot/v1/hub_api.proto': '84966b670176eb15b6c1286e39c0d1844f308cc3',
}

# Each route's request (None: it has no body) and answer in the schema.
TYPED = {
    ('/v1/pools', 'get'): (None, 'ListPoolsResponse'),
    ('/v1/select', 'post'): ('SelectAccountRequest', 'SelectAccountResponse'),
    ('/v1/health', 'get'): (None, 'HubHealthResponse'),
    ('/v1/ingest', 'post'): ('IngestRequest', 'IngestResponse'),
    ('/v1/status', 'get'): (None, 'AccountReport'),
    ('/v1/budget', 'get'): (None, 'CheckBudgetResponse'),
}
# Routes the schema has no message for: metrics are Prometheus text, not JSON.
# A new JSON route gets a message in Proto instead.
UNTYPED = {
    ('/metrics', 'get'),
}


def load(scratch):
    """The schema's message classes by name, compiled into the directory scratch."""
    for name, expected in PROTO_BLOBS.items():
        source = (HERE / 'proto' / name).read_bytes()
        blob = hashlib.sha1(b'blob %d\0' % len(source) + source).hexdigest()
        assert blob == expected, f'{name} is not the file of Proto {PROTO_TAG}: change it there, then copy it'
    compiled = Path(scratch) / 'allot.pb'
    if protoc.main(['protoc', f'-I{HERE / "proto"}', f'--descriptor_set_out={compiled}', *PROTO_BLOBS]) != 0:
        raise AssertionError(f'{", ".join(PROTO_BLOBS)} do not compile')
    pool = descriptor_pool.DescriptorPool()
    # protoc writes a file after the ones it imports.
    for file in descriptor_pb2.FileDescriptorSet.FromString(compiled.read_bytes()).file:
        pool.Add(file)
    return {name: message_factory.GetMessageClass(message)
            for file in PROTO_BLOBS
            for name, message in pool.FindFileByName(file).message_types_by_name.items()}


def parse(message, data):
    """data as a message; a field the schema doesn't have, or of another type, is refused."""
    return json_format.ParseDict(data, message(), ignore_unknown_fields=False)


def parse_report(messages, data):
    """The answer of /v1/status as an AccountReport.

    Fields the schema doesn't have are ignored, as its readers must: the hub
    also writes a key per window ID, and "<primary>ByModel", for older readers.
    The maps by window ID that replace those keys are parsed strictly.
    """
    for state in data['windowReports'].values():
        parse(messages['WindowReport'], state)
    for project in data['projects']:
        for usage in project['windowUsage'].values():
            parse(messages['ProjectWindowUsage'], usage)
    return json_format.ParseDict(data, messages['AccountReport'](), ignore_unknown_fields=True)


def parse_answer(messages, route, data):
    """The answer of a typed route as its message."""
    if route == ('/v1/status', 'get'):
        return parse_report(messages, data)
    return parse(messages[TYPED[route][1]], data)


def fields_set(message):
    """The full names of the fields set in a message and the messages in it."""
    names = set()
    for field, value in message.ListFields():
        names.add(field.full_name)
        if field.message_type:
            for item in value if field.is_repeated else [value]:
                names |= fields_set(item)
    return names


def fields_of(descriptor):
    """The full names of all fields of a message type and the types in it (none is recursive)."""
    names = set()
    for field in descriptor.fields:
        names.add(field.full_name)
        if field.message_type:
            names |= fields_of(field.message_type)
    return names


def routes(source):
    """The (path, method) pairs that C++ source registers with QHttpServer."""
    found = re.findall(r'\.route\(\s*"([^"]+)",\s*QHttpServerRequest::Method::(\w+),', source)
    calls = len(re.findall(r'\.route\(', source))
    assert calls == len(found), 'a route is registered without a literal path and one method, so it cannot be checked'
    return {(path, method.lower()) for path, method in found}


def check_routes(served):
    """Every served route has its messages, or is listed as having none."""
    unknown = served - set(TYPED) - UNTYPED
    assert not unknown, f'no Proto message for {sorted(unknown)}: add it to workfort.allot.v1 and to TYPED'
    gone = (set(TYPED) | UNTYPED) - served
    assert not gone, f'{sorted(gone)} is listed in hub_proto.py but not served'
