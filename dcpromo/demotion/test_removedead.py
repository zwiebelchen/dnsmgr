import socket
import unittest
from unittest.mock import patch

import removedead as r
from demote import DemotionError, bind_legacy

DEAD = dict(host='dc2.example.test', name='DC2', dn='CN=NTDS Settings,CN=DC2,CN=S', server='CN=DC2,CN=S', guid='g2', computer='CN=DC2,OU=DC', roles=['pdc', 'rid'])
OTHER = {**DEAD, 'host': 'dc3.example.test', 'name': 'DC3', 'guid': 'g3', 'roles': []}


class Plan(unittest.TestCase):
    def setUp(self):
        for name, value in (('controllers', lambda *a: [DEAD, OTHER]), ('last_success', lambda *a: None), ('say', lambda *a: None)):
            p = patch.object(r, name, value); p.start(); self.addCleanup(p.stop)

    def test_dead(self):
        with patch.object(r, 'reachable', return_value=''):
            self.assertEqual(r.plan(None, None, DEAD['host']), DEAD)

    def test_refuses_living_dc(self):
        with patch.object(r, 'reachable', return_value='10.0.0.2:389'), self.assertRaisesRegex(DemotionError, 'antwortet noch'):
            r.plan(None, None, DEAD['host'])

    def test_refuses_unknown_dc(self):
        with patch.object(r, 'reachable', return_value=''), self.assertRaisesRegex(DemotionError, 'Kein anderer'):
            r.plan(None, None, 'dc1.example.test')

    def test_apply_needs_confirmation(self):
        with patch.object(r, 'open_local', return_value=(None, None)), patch.object(r, 'reachable', return_value=''), \
             patch.object(r.os, 'geteuid', return_value=0), patch.object(r.signal, 'alarm'), patch.object(r, 'execute') as execute:
            for extra in ([], ['--confirm-host', DEAD['host']], ['--verified-backup'], ['--verified-backup', '--confirm-host', 'dc3.example.test']):
                with self.subTest(extra=extra), patch.object(r.sys, 'argv', ['x', 'apply', '--host', DEAD['host'], *extra]), self.assertRaises(DemotionError):
                    r.main()
            execute.assert_not_called()
            with patch.object(r.sys, 'argv', ['x', 'apply', '--host', DEAD['host'], '--verified-backup', '--confirm-host', DEAD['host']]):
                r.main()
            execute.assert_called_once()

    def test_nothing_removed_if_seizing_fails(self):
        with patch.object(r, 'run') as run, patch.object(r, 'roles_of', return_value=['pdc']), patch.object(r, 'text') as text, \
             self.assertRaisesRegex(DemotionError, 'noch nichts entfernt'):
            run.return_value.stdout = 'error'
            r.execute(None, None, DEAD)
        text.assert_not_called()


class Reachable(unittest.TestCase):
    def test_open_and_closed_port(self):
        with socket.create_server(('127.0.0.1', 0)) as s:
            port = s.getsockname()[1]
            with patch.object(r, 'PORTS', (port,)):
                self.assertEqual(r.reachable('127.0.0.1', 1), f'127.0.0.1:{port}')
        with patch.object(r, 'PORTS', (port,)):
            self.assertEqual(r.reachable('127.0.0.1', 1), '')

    def test_unknown_name(self):
        with patch.object(r.socket, 'getaddrinfo', side_effect=socket.gaierror):
            self.assertEqual(r.reachable('dc2.example.test'), '')


class LegacyBind(unittest.TestCase):
    ORIGINAL = b'options {\n\tdnssec-validation auto;\n\tlisten-on-v6 { any; };\n};\n'
    MOVED = b'options {\n\tdnssec-validation auto;\n\tforward only;\n\tlisten-on-v6 { none; };\n\tlisten-on port 5353 { 127.0.0.1; };\n};\n'

    def test_port_53_restored_other_options_kept(self):
        self.assertEqual(bind_legacy(self.MOVED, self.ORIGINAL), b'options {\n\tdnssec-validation auto;\n\tforward only;\n\tlisten-on-v6 { any; };\n};\n')

    def test_unexpected_configuration(self):
        for options in (self.ORIGINAL, self.MOVED.replace(b'};\n};', b'};\n\tlisten-on port 5353 { 127.0.0.1; };\n};')):
            with self.subTest(options=options), self.assertRaises(DemotionError):
                bind_legacy(options, self.ORIGINAL)


if __name__ == '__main__':
    unittest.main()
