"""Sitzungen der formularbasierten Anmeldung (Outlook Web Access 2003).

Exchange 2003 legt Benutzername und Kennwort verschlüsselt in ein Cookie.
Hier bleibt beides im Arbeitsspeicher des Dienstes; der Browser bekommt nur
eine zufällige Kennung. Nach einem Neustart des Dienstes melden sich alle
neu an.

Wie beim Original endet die Sitzung ohne Aktivität: nach 15 Minuten auf
einem öffentlichen, nach 24 Stunden auf einem privaten Computer.
"""
import secrets
import threading
import time


class Session:
    def __init__(self, user, password, trusted, basic, limit):
        self.user = user
        self.password = password
        self.trusted = trusted
        self.basic = basic
        self.limit = limit                   # Sekunden ohne Aktivität
        self.last = time.monotonic()


class Store:
    def __init__(self):
        self._lock = threading.Lock()
        self._sessions = {}
        self._fails = {}

    def _expire(self, now):
        for k in [k for k, s in self._sessions.items() if now - s.last > s.limit]:
            del self._sessions[k]
        for k in [k for k, (_n, t) in self._fails.items() if now - t > 900]:
            del self._fails[k]

    def create(self, user, password, trusted, basic, limit):
        token = secrets.token_urlsafe(32)
        with self._lock:
            self._expire(time.monotonic())
            self._sessions[token] = Session(user, password, trusted, basic, limit)
        return token

    def get(self, token, touch=True):
        """Sitzung zur Kennung; touch=False (Abfrage neuer Post) verlängert nicht."""
        if not token:
            return None
        now = time.monotonic()
        with self._lock:
            self._expire(now)
            s = self._sessions.get(token)
            if s and touch:
                s.last = now
            return s

    def drop(self, token):
        with self._lock:
            self._sessions.pop(token, None)

    # Nach fünf Fehlversuchen wächst die Wartezeit je Benutzer und Adresse
    def wait(self, key):
        with self._lock:
            n, t = self._fails.get(key, (0, 0))
        if n < 5:
            return 0
        return max(0, int(min(300, 2 ** (n - 1)) - (time.monotonic() - t)))

    def failed(self, key):
        with self._lock:
            n, _t = self._fails.get(key, (0, 0))
            self._fails[key] = (n + 1, time.monotonic())

    def succeeded(self, key):
        with self._lock:
            self._fails.pop(key, None)
