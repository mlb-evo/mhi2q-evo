"""Local certificate generation/review and legacy-X509 mTLS compatibility."""

import asyncio
import hashlib
import json
import os
from pathlib import Path
import ssl
import subprocess
import tempfile
import unittest

from tools.sdis.identity import create_identity, prepare_review, public_certificates, certificate_pin, prepare
from tools.sdis.client import load_config
from tools.sdis.transport import tls_context, Endpoint, open_tls


class IdentityTests(unittest.IsolatedAsyncioTestCase):
    @classmethod
    def setUpClass(cls):
        cls.temp = tempfile.TemporaryDirectory()
        cls.root = Path(cls.temp.name)
        cls.identity = create_identity(cls.root/'identity', 'test-sdis-01')
        cls.stock = cls.root/'stock.pem'
        # Two independent original certs, to catch loss of the stock intermediate.
        def openssl(*arguments):
            return subprocess.run(['openssl', *arguments], cwd=cls.root, check=True,
                                  stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
        openssl('req','-newkey','rsa:2048','-nodes','-x509','-days','1',
                '-subj','/CN=Legacy root','-addext','basicConstraints=CA:TRUE',
                '-addext','keyUsage=keyCertSign,cRLSign','-out','legacy-ca.pem','-keyout','legacy-ca.key')
        openssl('req','-newkey','rsa:2048','-nodes','-subj','/CN=MIB2 Device Certificate',
                '-out','legacy.csr','-keyout','legacy.key')
        # A v1 leaf and a noncritical CA basicConstraints match the saved firmware shape.
        openssl('x509','-req','-in','legacy.csr','-CA','legacy-ca.pem','-CAkey','legacy-ca.key',
                '-set_serial','123','-days','1','-out','legacy-cert.pem')
        cls.stock.write_bytes((cls.root/'legacy-ca.pem').read_bytes()+
                             (cls.identity/'root-ca.pem').read_bytes())
        openssl('req','-newkey','rsa:2048','-nodes','-x509','-days','1',
                '-subj','/CN=Second custom root','-addext','basicConstraints=critical,CA:TRUE',
                '-addext','keyUsage=critical,keyCertSign,cRLSign','-out','extra.pem','-keyout','extra.key')

    @classmethod
    def tearDownClass(cls):
        cls.temp.cleanup()

    def test_complete_review_preserves_every_original_byte_and_certificate(self):
        with tempfile.TemporaryDirectory() as temp:
            review = Path(temp)/'review'
            manifest = prepare_review(self.stock, self.root/'extra.pem', review)
            self.assertEqual((review/'sdis.pem.original').read_bytes(), self.stock.read_bytes())
            self.assertTrue((review/'sdis.pem').read_bytes().startswith(self.stock.read_bytes()))
            self.assertEqual(len(manifest['original_certificates']), 2)
            self.assertEqual(len(manifest['replacement_certificates']), 3)
            self.assertFalse(manifest['installed'])
            self.assertEqual(manifest['replacement_sha256'],
                             hashlib.sha256((review/'sdis.pem').read_bytes()).hexdigest())
            for file in review.iterdir():
                self.assertNotIn(b'PRIVATE KEY',file.read_bytes())
            with self.assertRaises(FileExistsError):
                prepare_review(self.stock, self.root/'extra.pem', review)

    def test_credentials_permissions_and_no_implicit_rotation(self):
        self.assertEqual(self.identity.stat().st_mode & 0o777, 0o700)
        for file in self.identity.iterdir():
            self.assertEqual(file.stat().st_mode & 0o777, 0o600)
        key_before = (self.identity/'root-ca-key.pem').read_bytes()
        with self.assertRaises(FileExistsError):
            create_identity(self.identity,'test-sdis-02')
        self.assertEqual((self.identity/'root-ca-key.pem').read_bytes(),key_before)
        with self.assertRaises(ValueError):
            create_identity(self.root/'bad','bad/name')
        self.assertFalse((self.root/'bad').exists())

    def test_prepare_generates_loadable_config_and_keeps_keys_out_of_review(self):
        with tempfile.TemporaryDirectory() as temp:
            identity, review = Path(temp)/'private', Path(temp)/'review'
            result = prepare(self.stock, self.root/'legacy-ca.pem', self.root/'legacy-cert.pem',
                             identity, review, 'test-sdis-02')
            self.assertEqual((result['original_cert_count'],result['replacement_cert_count']),(2,3))
            config = load_config(identity/'config.json')
            context = tls_context(**config['tls'])
            self.assertEqual(context.sdis_server_cert_sha256,
                             certificate_pin((self.root/'legacy-cert.pem').read_bytes()))
            self.assertEqual(config['broker']['server_name'],'MIB2 Device Certificate')
            self.assertTrue(config['tls']['legacy_x509'])
            self.assertFalse(config['tls']['legacy_tls'])
            self.assertEqual(config['device_id'],'test-sdis-02')
            for path in review.iterdir():
                self.assertNotIn(b'PRIVATE KEY',path.read_bytes())
            with self.assertRaises(FileExistsError):
                prepare(self.stock,self.root/'legacy-ca.pem',self.root/'legacy-cert.pem',
                        identity,review,'test-sdis-02')

    def test_private_and_public_output_overlap_rejected(self):
        with tempfile.TemporaryDirectory() as temp:
            target = Path(temp)/'private'
            with self.assertRaisesRegex(ValueError,'must be separate'):
                prepare(self.stock,self.root/'legacy-ca.pem',self.root/'legacy-cert.pem',
                        target,target/'review','test')
            self.assertFalse(target.exists())

    def test_private_keys_and_duplicate_ca_rejected(self):
        with self.assertRaisesRegex(ValueError,'private keys'):
            public_certificates(self.stock.read_bytes()+(self.identity/'client-key.pem').read_bytes())
        with tempfile.TemporaryDirectory() as temp:
            with self.assertRaisesRegex(ValueError,'already present'):
                prepare_review(self.stock,self.identity/'root-ca.pem',Path(temp)/'review')
            self.assertFalse((Path(temp)/'review').exists())

    async def test_legacy_chain_requires_compatibility_and_retains_chain_name_pin_checks(self):
        peer_bytes = []
        async def peer(reader,writer):
            try:
                peer_bytes.append(await reader.read(1))
            finally:
                writer.close()
                await writer.wait_closed()
        server_context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        server_context.load_cert_chain(self.root/'legacy-cert.pem',self.root/'legacy.key')
        server_context.load_verify_locations(self.identity/'root-ca.pem')
        server_context.verify_mode = ssl.CERT_REQUIRED
        server_context.maximum_version = ssl.TLSVersion.TLSv1_2
        server_context.set_ciphers('ECDHE-RSA-AES256-SHA')
        server = await asyncio.start_server(peer,'127.0.0.1',0,ssl=server_context)
        endpoint = Endpoint('127.0.0.1',server.sockets[0].getsockname()[1],'MIB2 Device Certificate')
        pin = certificate_pin((self.root/'legacy-cert.pem').read_bytes())
        loop = asyncio.get_running_loop()
        old_handler = loop.get_exception_handler()
        errors = []
        loop.set_exception_handler(lambda loop,ctx:errors.append(ctx))
        try:
            def context(**options):
                return tls_context(str(self.root/'legacy-ca.pem'),str(self.identity/'client-cert.pem'),
                                   str(self.identity/'client-key.pem'),server_cert_sha256=pin,**options)
            strict = context()
            strict.verify_flags |= ssl.VERIFY_X509_STRICT
            with self.assertRaises(ssl.SSLCertVerificationError):
                await open_tls(endpoint,strict)
            compatible = context(legacy_x509=True)
            self.assertTrue(compatible.check_hostname)
            self.assertEqual(compatible.verify_mode,ssl.CERT_REQUIRED)
            self.assertFalse(compatible.verify_flags & ssl.VERIFY_X509_STRICT)
            io = await open_tls(endpoint,compatible)
            await io.close()
            with self.assertRaises(ssl.SSLCertVerificationError):
                await open_tls(Endpoint(endpoint.host,endpoint.port,'wrong.example'),compatible)
            untrusted = tls_context(str(self.root/'extra.pem'),str(self.identity/'client-cert.pem'),
                                   str(self.identity/'client-key.pem'),legacy_x509=True,server_cert_sha256=pin)
            with self.assertRaises(ssl.SSLCertVerificationError):
                await open_tls(endpoint,untrusted)
            await asyncio.sleep(.02)
            self.assertTrue(all(isinstance(e.get('exception'),(ssl.SSLError,ConnectionResetError))
                                for e in errors))
            self.assertEqual(peer_bytes,[b''])
        finally:
            server.close()
            await server.wait_closed()
            loop.set_exception_handler(old_handler)


if __name__ == '__main__':
    unittest.main()
