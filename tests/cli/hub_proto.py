"""The hub's JSON against WorkFort's shared schema, workfort.allot.v1.

Other services read the hub with bindings generated from quota.proto. The hub
is C++ without them, so its bodies are checked against the schema here instead.
proto/ holds that file as Work-Fort/Proto released it: to move to a newer
release, copy the file from its tag and change PROTO_TAG and PROTO_BLOB.
"""

import hashlib
from pathlib import Path
import re

from google.protobuf import descriptor_pb2, descriptor_pool, json_format, message_factory
from grpc_tools import protoc

HERE = Path(__file__).resolve().parent
PROTO = 'workfort/allot/v1/quota.proto'
PROTO_TAG = 'v0.42.0'
# `git rev-parse <tag>:proto/workfort/allot/v1/quota.proto` in Work-Fort/Proto.
PROTO_BLOB = '74af9b17f42e9ab45e3426fac5d36122708f14ce'

# Each route's request (None: it has no body) and answer in the schema.
TYPED = {
    ('/v1/pools', 'get'): (None, 'ListPoolsResponse'),
    ('/v1/select', 'post'): ('SelectAccountRequest', 'SelectAccountResponse'),
}
# Routes the schema has no message for. Only allot's own clients and monitoring
# call them; a route that other services call gets a message in Proto instead.
UNTYPED = {
    ('/v1/health', 'get'),
    ('/v1/ingest', 'post'),
    ('/v1/status', 'get'),
    ('/v1/budget', 'get'),
    ('/metrics', 'get'),
}


def load(scratch):
    """The schema's message classes by name, compiled into the directory scratch."""
    source = (HERE / 'proto' / PROTO).read_bytes()
    blob = hashlib.sha1(b'blob %d\0' % len(source) + source).hexdigest()
    assert blob == PROTO_BLOB, f'{PROTO} is not the file of Proto {PROTO_TAG}: change it there, then copy it'
    compiled = Path(scratch) / 'quota.pb'
    if protoc.main(['protoc', f'-I{HERE / "proto"}', f'--descriptor_set_out={compiled}', PROTO]) != 0:
        raise AssertionError(f'{PROTO} does not compile')
    pool = descriptor_pool.DescriptorPool()
    for file in descriptor_pb2.FileDescriptorSet.FromString(compiled.read_bytes()).file:
        pool.Add(file)
    messages = pool.FindFileByName(PROTO).message_types_by_name
    return {name: message_factory.GetMessageClass(message) for name, message in messages.items()}


def parse(message, data):
    """data as a message; a field the schema doesn't have, or of another type, is refused."""
    return json_format.ParseDict(data, message(), ignore_unknown_fields=False)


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
