// Rahmen von Outlook Web Access 2003: Teiler, Meldung neuer Post
(function () {
  function $(i) { return document.getElementById(i); }
  var nav = $("navbar"), w = null;
  try { w = localStorage.getItem("owa.navw"); } catch (e) {}
  if (w) nav.style.width = w + "px";
  $("split").onmousedown = function (e) {
    e.preventDefault(); $("shield").style.display = "block"; document.body.style.cursor = "col-resize";
    document.onmousemove = function (m) { nav.style.width = Math.max(60, Math.min(420, m.clientX)) + "px"; };
    document.onmouseup = function () {
      document.onmousemove = document.onmouseup = null; $("shield").style.display = "none"; document.body.style.cursor = "";
      try { localStorage.setItem("owa.navw", parseInt(nav.style.width, 10)); } catch (e2) {}
    };
  };
  window.reloadNav = function () { if (window.navbar.reloadTreeRows) window.navbar.reloadTreeRows(); };
  var last = 0;
  function beep() {
    try {
      var c = new AudioContext(), o = c.createOscillator(), g = c.createGain();
      o.connect(g); g.connect(c.destination); o.frequency.value = 880; g.gain.setValueAtTime(.1, c.currentTime);
      g.gain.exponentialRampToValueAtTime(.001, c.currentTime + .5); o.start(); o.stop(c.currentTime + .5);
    } catch (e) {}
  }
  function ping() {
    var x = new XMLHttpRequest();
    x.open("GET", OWA_PREFIX + "/ping", true);
    x.onload = function () {
      if (x.status == 440) { location.href = OWA_PREFIX + "/logon?reason=3"; return; }
      if (x.status != 200) return;
      var r = JSON.parse(x.responseText);
      if (last && r.next > last && r.unseen) {
        window.reloadNav();
        if (OWA_SOUND) beep();
        if (OWA_NOTIFY) {
          $("nintext").getElementsByTagName("span")[0].textContent = "Sie haben " + (r.next - last > 1 ? "neue Nachrichten." : "eine neue Nachricht.");
          $("nin").style.display = "block";
        }
      }
      last = r.next;
    };
    x.send();
  }
  $("ninclose").onclick = function () { $("nin").style.display = "none"; return false; };
  $("nintext").onclick = function () { $("nin").style.display = "none"; window.viewer.location.href = OWA_PREFIX + "/folder"; return false; };
  ping(); setInterval(ping, 60000);
})();
