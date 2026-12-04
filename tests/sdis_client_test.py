"""Local mTLS peer simulator. Never connects to a head unit.

The simulator writes literal wire fields independently of the client encoders.
"""
import asyncio
import json
import hashlib
from pathlib import Path
import ssl
import struct
import subprocess
import tempfile
import unittest
from unittest.mock import patch
from uuid import UUID

from tools.sdis import client
from tools.sdis.broker import Reader, read_instance
from tools.sdis.comm import reply_service_handle, static_init_message, destroy_stub_message, decode_stub_failed
from tools.sdis.dispatch import decode_notification
from tools.sdis.transport import PacketIO, Endpoint, open_tls, tls_context


def uid(value):
    return UUID(value).bytes


def text(value):
    raw = value.encode()
    return b'\x00\x00' + struct.pack('>h', len(raw)) + raw


class Simulator:
    def __init__(self, drop=False):
        self.drop = drop
        self.connections = 0
        self.pauses = 0
        self.registrations = []
        self.unregistrations = []
        self.destroyed = []
        self.inits = []
        self.errors = []
        self.tasks = set()
        self.certificates = []

    async def send(self, writer, payload):
        writer.write(struct.pack('>I', len(payload)) + payload)
        await writer.drain()

    async def recv(self, reader):
        size = struct.unpack('>I', await reader.readexactly(4))[0]
        return await reader.readexactly(size)

    async def broker(self, reader, writer):
        task = asyncio.current_task()
        self.tasks.add(task)
        try:
            self.certificates.append(writer.get_extra_info('peercert'))
            self.connections += 1
            agent = 0x122 + self.connections
            self.agent = agent
            init = await self.recv(reader)
            self.inits.append(init)
            assert init == bytes.fromhex('000580010000'), init.hex()
            await self.send(writer, bytes.fromhex('010064a50001'))
            assert await self.recv(reader) == b'\x02\xa5'
            await self.send(writer, struct.pack('>BH', 9, 100) +
                            uid('8d4f7cec-be0c-49b7-b1b6-1e3e4c26b847') + struct.pack('>I', 0) +
                            uid('8935d19b-313a-5d23-bf1f-64bc869ad5a7') + struct.pack('>HH', agent, 7))
            payload = await self.recv(reader)
            kind, caller, proxy = struct.unpack('>BHH', payload[:5])
            assert (kind, caller) == (3, agent)
            await self.send(writer, struct.pack('>BHH', 4, proxy, 9))
            assert await self.recv(reader) == bytes.fromhex('070009')
            announce = await self.recv(reader)
            assert announce[:5] == bytes.fromhex('0600090000')
            await self.send(writer, struct.pack('>BHH', 3, 100, 8) +
                            uid('78a07e56-255a-4309-8bde-b1e1c73bc71c') + struct.pack('>I', agent))
            result = await self.recv(reader)
            _, remote_proxy, callback = struct.unpack('>BHH', result)
            assert remote_proxy == 8
            await self.send(writer, struct.pack('>BH', 7, callback))
            self.broker_writer = writer
            self.agent_callback = callback
            while True:
                payload = await self.recv(reader)
                kind, stub, method = struct.unpack('>BHH', payload[:5])
                assert (kind, stub) == (6, 9)
                rd = Reader(payload[5:])
                instance = read_instance(rd)
                home = struct.unpack('>H', rd.take(2))[0]
                rd.finish()
                assert home == agent
                identity_bytes = payload[5:-2]
                if method == 1:
                    action, resolved = 0, 200
                elif method == 2:
                    self.registrations.append(instance.handle)
                    action, resolved = 0, agent
                elif method == 3:
                    self.unregistrations.append(instance.handle)
                    action, resolved = 1, agent
                else:
                    raise AssertionError(method)
                events = b'\x00' + struct.pack('>i', 1) + b'\x00' + struct.pack('>ii', action, 0)
                await self.send(writer, struct.pack('>BHH', 6, callback, 2) +
                                events + identity_bytes + struct.pack('>H', resolved))
        except (asyncio.IncompleteReadError, ConnectionError):
            pass
        except Exception as error:
            self.errors.append(error)
        finally:
            writer.close()
            try:
                await writer.wait_closed()
            except OSError:
                pass
            self.tasks.discard(task)

    async def home(self, reader, writer):
        task = asyncio.current_task()
        self.tasks.add(task)
        try:
            self.certificates.append(writer.get_extra_info('peercert'))
            init = await self.recv(reader)
            assert init == struct.pack('>BBHH', 0, 5, self.agent, 7), init.hex()
            self.inits.append(init)
            await self.send(writer, bytes.fromhex('0100c8a50001'))
            assert await self.recv(reader) == b'\x02\xa5'
            links = {}
            while True:
                payload = await self.recv(reader)
                if payload[0] == 12:
                    _, caller, proxy, identity, handle, reply, reply_handle, callback = struct.unpack(
                        '>BHH16sI16sIH', payload)
                    assert caller == self.agent
                    assert reply_handle & 0xffff0000 == (0x80000000 | self.agent << 16)
                    request = 100 + len(links)
                    role = str(UUID(bytes=identity))
                    links[request] = (role, callback)
                    await self.send(writer, struct.pack('>BHHH', 13, proxy, request, request + 100))
                elif payload[0] == 7:
                    assert struct.unpack('>H', payload[1:])[0] in links
                elif payload[0] == 5:
                    self.destroyed.append(struct.unpack('>H', payload[1:])[0])
                else:
                    _, request, method = struct.unpack('>BHH', payload[:5])
                    role, callback = links[request]
                    async def notify(mid, args):
                        await self.send(writer, struct.pack('>BHH', 6, callback, mid) + args)
                    if role == 'ec3859ab-0660-4557-8339-69dc874fe86b':
                        assert method == 3
                        await notify(4, payload[5:] + struct.pack('>ii', 0, 0))
                    elif role == 'bacc7eeb-475f-4a14-ad22-d3b237ca4c1b':
                        assert method == 5
                        await notify(11, bytes.fromhex('00000000ff'))
                        await notify(9, bytes.fromhex('00000000ff'))
                        await notify(12, text('PRIVATE-VIN') + b'\xff')
                    elif role == '0f18f39e-8ba2-4652-9298-39ffbea5b9fe':
                        assert method == 9
                        await notify(14, bytes.fromhex('000000000300000001ff'))
                        await notify(24, bytes.fromhex('00000000ff'))
                    elif role == '848d4459-b390-4cdf-b374-6d4783690a1b':
                        if method == 14:
                            await notify(37, bytes.fromhex('00000000ff'))
                            await notify(27, bytes.fromhex('00000000ff'))
                            await notify(22, b'unknown-complex-callback')
                        elif method == 6:
                            self.pauses += 1
                            await notify(27, bytes.fromhex('00000001ff'))
                            if self.drop and self.pauses == 1:
                                await self.send(self.broker_writer, b'\x0a')
                        else:
                            raise AssertionError(method)
                    else:
                        raise AssertionError(role)
        except (asyncio.IncompleteReadError, ConnectionError):
            pass
        except Exception as error:
            self.errors.append(error)
        finally:
            writer.close()
            try:
                await writer.wait_closed()
            except OSError:
                pass
            self.tasks.discard(task)

    async def stop(self):
        for task in tuple(self.tasks):
            task.cancel()
        await asyncio.gather(*tuple(self.tasks), return_exceptions=True)


class ClientTLS(unittest.IsolatedAsyncioTestCase):
    @classmethod
    def setUpClass(cls):
        cls.temp = tempfile.TemporaryDirectory()
        cls.root = Path(cls.temp.name)
        def openssl(*args):
            subprocess.run(['openssl', *args], cwd=cls.root, check=True,
                           stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
        openssl('req', '-x509', '-newkey', 'rsa:2048', '-nodes', '-days', '1',
                '-subj', '/CN=Test CA', '-addext', 'keyUsage=critical,keyCertSign,cRLSign', '-keyout', 'ca.key', '-out', 'ca.pem')
        for name, usage in [('server', 'serverAuth'), ('client', 'clientAuth')]:
            openssl('req', '-newkey', 'rsa:2048', '-nodes', '-subj', '/CN=localhost',
                    '-keyout', name+'.key', '-out', name+'.csr')
            (cls.root / (name+'.ext')).write_text('basicConstraints=critical,CA:FALSE\nkeyUsage=critical,digitalSignature,keyEncipherment\nextendedKeyUsage='+usage+'\nsubjectAltName=DNS:localhost\n')
            openssl('x509', '-req', '-in', name+'.csr', '-CA', 'ca.pem', '-CAkey', 'ca.key',
                    '-CAcreateserial', '-days', '1', '-extfile', name+'.ext', '-out', name+'.pem')
        cls.context = tls_context(str(cls.root/'ca.pem'), str(cls.root/'client.pem'), str(cls.root/'client.key'))
        cls.server_context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        cls.server_context.maximum_version = ssl.TLSVersion.TLSv1_2
        cls.server_context.set_ciphers("ECDHE-RSA-AES256-SHA")
        cls.server_context.load_cert_chain(cls.root/'server.pem', cls.root/'server.key')
        cls.server_context.load_verify_locations(cls.root/'ca.pem')
        cls.server_context.verify_mode = ssl.CERT_REQUIRED

    @classmethod
    def tearDownClass(cls):
        cls.temp.cleanup()

    async def asyncSetUp(self):
        self.sim = Simulator()
        self.servers = [await asyncio.start_server(handler, '127.0.0.1', 0, ssl=self.server_context)
                        for handler in (self.sim.broker, self.sim.home)]
        routes = [{'host':'127.0.0.1', 'port':server.sockets[0].getsockname()[1],
                   'server_name':'localhost'} for server in self.servers]
        self.config = {'device_id':'test-device', 'broker':dict(routes[0], agent_id=100),
                       'routes':{'200':routes[1]}}
        self.events = []

    async def asyncTearDown(self):
        for server in self.servers:
            server.close()
            await server.wait_closed()
        await self.sim.stop()
        self.assertEqual(self.sim.errors, [])

    async def test_registration_callbacks_pause_and_clean_shutdown(self):
        await client.run_client(self.config, self.context, self.events.append, .05, 0, True)
        self.assertEqual(self.sim.pauses, 1)
        self.assertEqual(self.sim.registrations, [0x81230001, 0x81230002, 0x81230003, 0x81230004])
        self.assertEqual(self.sim.unregistrations, list(reversed(self.sim.registrations)))
        self.assertEqual(len(self.sim.destroyed), 4)
        self.assertTrue(all(self.sim.certificates))
        self.assertNotIn('PRIVATE-VIN', json.dumps(self.events))
        self.assertNotIn('test-device', json.dumps(self.events))
        self.assertTrue(any(e.get('value', {}).get('unsupported_callback') for e in self.events))

    async def test_reconnect_resets_ids_and_never_replays_pause(self):
        self.sim.drop = True
        with patch.object(client, 'RECONNECT_DELAY_SECONDS', 0):
            await client.run_client(self.config, self.context, self.events.append, .05, 1, True)
        self.assertEqual(self.sim.connections, 2)
        self.assertEqual(self.sim.pauses, 1)
        self.assertEqual(self.sim.registrations[4:], [0x81240001, 0x81240002, 0x81240003, 0x81240004])
        self.assertTrue(any(e['event'] == 'session_lost' and e['pause_attempted'] for e in self.events))

    async def test_hostname_verification(self):
        endpoint = Endpoint('127.0.0.1', self.servers[0].sockets[0].getsockname()[1], 'wrong.example')
        loop = asyncio.get_running_loop()
        old_handler = loop.get_exception_handler()
        errors = []
        loop.set_exception_handler(lambda loop, context: errors.append(context))
        try:
            with self.assertRaises(ssl.SSLCertVerificationError):
                await open_tls(endpoint, self.context)
            await asyncio.sleep(.02)
            self.assertTrue(all(isinstance(e.get("exception"), (ConnectionResetError, ssl.SSLError))
                                for e in errors))
        finally:
            loop.set_exception_handler(old_handler)

    async def test_server_pin_match_and_mismatch_before_comm(self):
        pin = hashlib.sha256(ssl.PEM_cert_to_DER_cert((self.root/'server.pem').read_text())).hexdigest()
        context = tls_context(str(self.root/'ca.pem'), str(self.root/'client.pem'),
                              str(self.root/'client.key'), server_cert_sha256=pin)
        endpoint = Endpoint('127.0.0.1', self.servers[0].sockets[0].getsockname()[1], 'localhost')
        io = await open_tls(endpoint, context)
        await io.close()
        context = tls_context(str(self.root/'ca.pem'), str(self.root/'client.pem'),
                              str(self.root/'client.key'), server_cert_sha256='0'*64)
        with self.assertRaisesRegex(ssl.SSLCertVerificationError, 'pin mismatch'):
            await open_tls(endpoint, context)
        self.assertEqual(self.sim.inits, [])

    async def test_missing_client_certificate_rejected(self):
        context = ssl.create_default_context(cafile=str(self.root/'ca.pem'))
        context.set_ciphers("ECDHE-RSA-AES256-SHA")
        endpoint = Endpoint('127.0.0.1', self.servers[0].sockets[0].getsockname()[1], 'localhost')
        loop = asyncio.get_running_loop()
        old_handler = loop.get_exception_handler()
        errors = []
        loop.set_exception_handler(lambda loop, ctx: errors.append(ctx))
        try:
            with self.assertRaises((ssl.SSLError, ConnectionError)):
                await open_tls(endpoint, context)
            await asyncio.sleep(.02)
            self.assertTrue(all(isinstance(e.get("exception"), ssl.SSLError) for e in errors))
            self.assertEqual(self.sim.connections, 0)
        finally:
            loop.set_exception_handler(old_handler)

    async def test_epoch_change_invalidates_session(self):
        session = client.Session(self.config, self.context, self.events.append)
        try:
            await session.start()
            await self.sim.send(self.sim.broker_writer,
                struct.pack('>BHH', 6, self.sim.agent_callback, 0) + bytes.fromhex('00000000010000c80002'))
            with self.assertRaisesRegex(client.SessionLost, 'epoch changed'):
                await session.observe(.05)
        finally:
            await session.close()

    async def test_missing_route_fails_closed(self):
        self.config['routes'] = {}
        with self.assertRaisesRegex(ValueError, 'No explicit route'):
            await client.run_client(self.config, self.context, self.events.append, .05, 0)
        self.assertEqual(self.sim.pauses, 0)


class CodecTests(unittest.IsolatedAsyncioTestCase):
    def test_lifecycle_literal_vectors(self):
        self.assertEqual(static_init_message(0x123, 7), bytes.fromhex('000501230007'))
        self.assertEqual(destroy_stub_message(9), bytes.fromhex('050009'))
        self.assertEqual(reply_service_handle(0x123, 4), 0x81230004)
        self.assertEqual(decode_stub_failed(bytes.fromhex('0b000704')), {'proxy_id':7, 'error':4})

    def test_legacy_x509_requires_explicit_pin(self):
        with self.assertRaisesRegex(ValueError, 'requires an explicit'):
            tls_context('unused', 'unused', 'unused', legacy_x509=True)
        with self.assertRaisesRegex(ValueError, '64 SHA256'):
            tls_context('unused', 'unused', 'unused', server_cert_sha256='bad')

    def test_metadata_and_factory_reset(self):
        self.assertEqual(decode_notification('media', 32, bytes.fromhex('00000000020006000eff')),
                         {'request_ids':[6,14], 'is_valid':True})
        self.assertEqual(decode_notification('master_control', 12, text('secret')+b'\xff')['vin'], 'received')
        self.assertTrue(decode_notification('master_control', 4, b'')['factory_reset_notification'])
        for args in (bytes.fromhex('00ffffffff00'), bytes.fromhex('000000000100')):
            with self.assertRaises(ValueError):
                decode_notification('media', 32, args)

    async def test_transport_limits_and_truncation(self):
        for raw, error in [(bytes.fromhex('00200000'), ValueError),
                           (bytes.fromhex('00000002ff'), ConnectionError),
                           (bytes.fromhex('00000000'), ValueError)]:
            reader = asyncio.StreamReader()
            reader.feed_data(raw)
            reader.feed_eof()
            with self.assertRaises(error):
                await PacketIO(reader, None).recv()

    async def test_locked_state_withholds_pause(self):
        session = client.Session({}, None, lambda e: None)
        session.state = {('master_control',11):{'lock_state':1,'is_valid':True},
                         ('master_control',9):{'block_state':0,'is_valid':True},
                         ('media',37):{'possible':0,'is_valid':True}}
        latch = client.ControlLatch()
        with self.assertRaisesRegex(RuntimeError, 'Pause withheld'):
            await session.pause_once(latch)
        self.assertFalse(latch.attempted)

    def test_plan_does_not_open_connection_or_credentials(self):
        with tempfile.TemporaryDirectory() as temp:
            path = Path(temp)/'config.json'
            path.write_text(json.dumps({'device_id':'custom', 'broker':{'host':'example.invalid',
                'port':21600, 'server_name':'example.invalid', 'agent_id':100}, 'routes':{},
                'tls':{'ca_file':'missing', 'cert_file':'missing', 'key_file':'missing'}}))
            with patch('sys.argv', ['client','plan','--config',str(path)]), \
                 patch.object(client,'tls_context',side_effect=AssertionError('TLS called')), \
                 patch.object(client,'run_client',side_effect=AssertionError('connect called')), \
                 patch('builtins.print'):
                client.main()
            path.write_text('{}')
            with self.assertRaises(ValueError):
                client.load_config(path)

    async def test_uncertain_send_marks_latch_before_transmission(self):
        session = client.Session({}, None, lambda e: None)
        session.state = {('master_control',11):{'lock_state':0,'is_valid':True},
                         ('master_control',9):{'block_state':0,'is_valid':True},
                         ('media',37):{'possible':0,'is_valid':True}}
        class FailingIO:
            async def send(self, payload):
                raise ConnectionError('uncertain write')
        class Link:
            request_stub_id = 100
        session.links['media'] = (200, Link())
        session.channels[200] = FailingIO()
        latch = client.ControlLatch()
        with self.assertRaises(ConnectionError):
            await session.pause_once(latch)
        self.assertTrue(latch.attempted)
        await session.pause_once(latch)


if __name__ == '__main__':
    unittest.main()
