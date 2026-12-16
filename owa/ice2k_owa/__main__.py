"""Start: python3 -m ice2k_owa  (Einstellungen in /etc/ice2k/owa.conf)."""
import sys

from . import config
from .web import create_app


def main():
    cfg = config.load()
    app = create_app(cfg)
    if "--debug" in sys.argv:
        app.run(host=cfg["listen"], port=int(cfg["port"]), debug=True)
        return
    from waitress import serve
    # hinter Apache (ProxyPass /exchange): echte Adresse und Schema übernehmen
    serve(app, host=cfg["listen"], port=int(cfg["port"]), threads=8, ident="ice2k-owa",
          trusted_proxy="127.0.0.1", trusted_proxy_headers={"x-forwarded-for", "x-forwarded-proto",
                                                            "x-forwarded-host"},
          clear_untrusted_proxy_headers=True)


if __name__ == "__main__":
    main()
