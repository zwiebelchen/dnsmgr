// Outlook Web Access 2003 (ice2k) -- ergänzt owa.js
function $(id) { return document.getElementById(id); }
function openTask(url) { return owaOpen(url, "", 640, 480); }
function store(k, v) {
  try { if (v === undefined) return localStorage.getItem("owa." + k); localStorage.setItem("owa." + k, v); } catch (e) {}
  return null;
}
function post(url, data, done) {
  var x = new XMLHttpRequest(), s = [];
  for (var k in data) s.push(encodeURIComponent(k) + "=" + encodeURIComponent(data[k]));
  x.open("POST", url, true);
  x.setRequestHeader("Content-Type", "application/x-www-form-urlencoded");
  x.onload = function () {
    if (x.status == 440) { alert("Ihre Sitzung ist abgelaufen. Melden Sie sich erneut an."); (window.opener || window).top.location.href = OWA_PREFIX + "/logon?reason=3"; return; }
    if (x.status >= 400) { alert("Der Vorgang konnte nicht ausgeführt werden (" + x.status + ")."); return; }
    if (done) done(x);
  };
  x.onerror = function () { alert("Der Server ist nicht erreichbar."); };
  x.send(s.join("&"));
  return false;
}
function refreshOpener() { try { if (window.opener.OWA_FOLDER) window.opener.softReload(); } catch (e) {} }

// Navigationsbereich ---------------------------------------------------
var navUp, navDown;
function initNav(up, down) {
  navUp = up; navDown = down;
  if (store("tree") == "0") toggleTree(true);
  if (store("links") == "0") toggleLinks(true);
  syncNav();
}
function toggleTree(init) {
  var shut = $("tree").className.indexOf("shut") < 0;
  $("tree").className = shut ? "tree shut" : "tree"; $("treeico").src = shut ? navDown : navUp;
  if (init !== true) store("tree", shut ? "0" : "1");
  return false;
}
function toggleLinks(init) {
  var small = $("links").className.indexOf("small") < 0, i = $("qlimg");
  $("links").className = small ? "links small" : "links"; i.src = i.getAttribute(small ? "data-show" : "data-hide");
  if (init !== true) store("links", small ? "0" : "1");
}
// nur den Ordnerbaum neu holen, damit nichts flackert
function reloadTreeRows() {
  var x = new XMLHttpRequest();
  x.open("GET", OWA_PREFIX + "/nav", true);
  x.onload = function () {
    var t = x.status == 200 && new DOMParser().parseFromString(x.responseText, "text/html").getElementById("tree");
    if (t) { $("tree").innerHTML = t.innerHTML; syncNav(); }
  };
  x.send();
}
// angezeigten Ordner im Baum markieren
function syncNav() {
  var loc, as = document.querySelectorAll(".tree a");
  try { loc = parent.viewer.location; } catch (e) { return; }
  var f = /[?&]f=([^&]*)/.exec(loc.search), raw = f ? decodeURIComponent(f[1].replace(/\+/g, " ")) : "INBOX";
  for (var i = 0; i < as.length; i++) {
    var p = as[i].pathname, r = as[i].getAttribute("data-raw");
    as[i].classList.toggle("sel", p == loc.pathname && (!r || r == raw));
  }
}

// Liste ----------------------------------------------------------------
var flagSrc = "", curRow = null, readTimer = null;
function rowsAll() { return document.querySelectorAll("#listpane tr[data-id]"); }
function selectedIds() {
  var out = [], r = document.querySelectorAll("tr.sel[data-id], .card.sel[data-id]");
  for (var i = 0; i < r.length; i++) out.push(r[i].getAttribute("data-id"));
  return out;
}
function initList(src) {
  flagSrc = src;
  var lp = $("listpane"), pv = $("pvsplit");
  lp.addEventListener("contextmenu", function (e) {
    var tr = e.target.closest("tr[data-id]"), fl = e.target.closest("td.flag");
    if (!tr) return;
    e.preventDefault();
    if (!tr.classList.contains("sel")) pick(tr, {});
    showMenu(fl ? "flagmenu" : "ctx", e);
  });
  document.addEventListener("keydown", listKey);
  if (pv) {
    var right = $("panes").className == "split-right", key = right ? "w" : "h", v = store("pv" + key);
    if (v) $("panes").style.setProperty("--" + key, v);
    pv.onmousedown = function (e) {
      e.preventDefault(); $("pv").style.pointerEvents = "none";
      document.onmousemove = function (m) {
        var b = $("panes").getBoundingClientRect(), n = right ? (m.clientX - b.left) / b.width : (m.clientY - b.top) / b.height;
        v = Math.round(Math.max(.15, Math.min(.85, n)) * 1000) / 10 + "%"; $("panes").style.setProperty("--" + key, v);
      };
      document.onmouseup = function () { document.onmousemove = document.onmouseup = null; $("pv").style.pointerEvents = ""; store("pv" + key, v); };
    };
  }
}
function showMenu(id, e) {
  hideMenus(); var m = $(id); m.style.display = "block";
  m.style.left = Math.max(0, Math.min(e.clientX, innerWidth - m.offsetWidth - 4)) + "px";
  m.style.top = Math.max(0, Math.min(e.clientY, innerHeight - m.offsetHeight - 4)) + "px";
}
function hideMenus() { document.querySelectorAll(".menu").forEach(function (m) { m.style.display = "none"; }); }
document.addEventListener("click", function () { setTimeout(hideMenus, 0); });
function toggleMenu(id, ev) {
  var m = $(id), on = m.style.display != "block";
  hideMenus(); m.style.display = on ? "block" : "none"; ev.stopPropagation(); return false;
}
function visibleRows() { return Array.prototype.filter.call(rowsAll(), function (r) { return r.offsetParent; }); }
function pick(row, ev) {
  var rows = visibleRows(), i = rows.indexOf(row), a = curRow ? rows.indexOf(curRow) : -1;
  if (ev.shiftKey && a >= 0) rows.forEach(function (r, n) { r.classList.toggle("sel", n >= Math.min(a, i) && n <= Math.max(a, i)); });
  else if (ev.ctrlKey) { row.classList.toggle("sel"); curRow = row; return false; }
  else {
    rowsAll().forEach(function (r) { r.classList.toggle("sel", r == row); });
    if (curRow != row) showPreview(row);
  }
  curRow = ev.shiftKey ? curRow : row;
  row.scrollIntoView({ block: "nearest" });
  return false;
}
function showPreview(row) {
  if (OWA_PREVIEW == "off") return;
  if (OWA_READ == "select" && curRow) markRows([curRow], "read");
  clearTimeout(readTimer);
  $("pv").src = OWA_PREFIX + "/preview?f=" + encodeURIComponent(OWA_FOLDER) + "&uid=" + row.getAttribute("data-id");
  if (OWA_READ == "delay") readTimer = setTimeout(function () { markRows([row], "read"); }, OWA_DELAY * 1000);
}
function markRows(rows, act) {
  rows = rows.filter(function (r) { return r.isConnected && r.classList.contains("unread") == (act == "read"); });
  if (!rows.length) return false;
  rows.forEach(function (r) {
    r.classList.toggle("unread", act == "unread");
    var im = r.querySelector("img.mi"); if (im) im.src = im.src.replace(/icon-msg-(un)?read/, act == "read" ? "icon-msg-read" : "icon-msg-unread");
  });
  return post(OWA_PREFIX + "/mark", { f: OWA_FOLDER, act: act, uids: rows.map(function (r) { return r.getAttribute("data-id"); }).join(",") }, reloadTree);
}
function selRows() { return Array.prototype.slice.call(document.querySelectorAll("tr.sel[data-id]")); }
function markSel(act) { return markRows(selRows(), act); }
function reloadTree() { try { parent.reloadNav(); } catch (e) {} }
function softReload() { location.reload(); }
function flagClick(td, ev) {
  ev.stopPropagation();
  applyFlag([td.parentNode], td.className.indexOf("f-none") >= 0 || td.className.indexOf("f-complete") >= 0 ? "red" : "complete");
  return false;
}
function setFlag(c) { applyFlag(selRows(), c); return false; }
function applyFlag(rows, c) {
  rows.forEach(function (r) { var td = r.querySelector("td.flag"); td.className = "flag f-" + (c || "none"); td.firstChild.src = flagSrc.replace("flag-empty", "flag-" + (c || "empty")); });
  post(OWA_PREFIX + "/mark", { f: OWA_FOLDER, act: "flag-" + c, uids: rows.map(function (r) { return r.getAttribute("data-id"); }).join(",") });
}
function delMsgs(ev) {
  if (ev && ev.shiftKey && selRows().length) {
    if (!confirm("Möchten Sie die ausgewählten Elemente endgültig löschen?")) return false;
    $("actform").hard.value = "1";
  }
  return mailAction("delete");
}
function listKey(e) {
  if (/INPUT|SELECT|TEXTAREA/.test(e.target.tagName)) return;
  var k = e.key, rows = visibleRows(), i = curRow ? rows.indexOf(curRow) : -1, hit = true;
  if (k == "ArrowDown" && rows[i + 1]) pick(rows[i + 1], {});
  else if (k == "ArrowUp" && rows[i - 1]) pick(rows[i - 1], {});
  else if (k == "Enter") openSelected();
  else if (k == "Delete") delMsgs(e);
  else if (e.ctrlKey && k.toLowerCase() == "r") replyTo(e.shiftKey ? "replyall" : "reply");
  else if (e.ctrlKey && e.shiftKey && k.toLowerCase() == "f") replyTo("forward");
  else if (e.ctrlKey && k == "q") markSel("read");
  else if (e.ctrlKey && k == "u") markSel("unread");
  else hit = false;
  if (hit) e.preventDefault();
}
function toggleGroup(td) {
  var tb = td.parentNode.parentNode.nextElementSibling, im = td.querySelector("img"), on = tb.style.display == "none";
  tb.style.display = on ? "" : "none"; im.src = im.getAttribute(on ? "data-minus" : "data-plus");
}
function addJunk(list, addr) {
  return post(OWA_PREFIX + "/junk/add", { list: list, addr: addr }, function (x) {
    var r = JSON.parse(x.responseText); alert(r.error || addr + " wurde zur Liste hinzugefügt.");
  });
}
function junkSel(list) {
  var r = selRows()[0]; if (!r) return false;
  var x = new XMLHttpRequest();
  x.open("GET", OWA_PREFIX + "/preview?ajax=1&f=" + encodeURIComponent(OWA_FOLDER) + "&uid=" + r.getAttribute("data-id"));
  x.onload = function () {
    var a = new DOMParser().parseFromString(x.responseText, "text/html").querySelector(".pvhead a.rcp");
    if (a) addJunk(list, a.getAttribute("data-addr"));
  };
  x.send(); return false;
}

// Nachricht ------------------------------------------------------------
var rcpAddr = "";
function rcpMenu(a, e) { rcpAddr = a.getAttribute("data-addr"); showMenu("rcpmenu", e); return false; }
function rcpJunk(list) { return addJunk(list, rcpAddr); }
function showExternal() { var f = $("htmlbody"); f.src = f.src + "&ext=1"; $("extbar").style.display = "none"; return false; }
function sendReceipt(f, uid) { return post(OWA_PREFIX + "/receipt", { f: f, uid: uid }, function () { $("recbar").style.display = "none"; }); }

// Verfassen ------------------------------------------------------------
var dirty = false;
function initCompose(mode) {
  var f = document.forms.compose, ed = $("editor");
  try { document.execCommand("styleWithCSS", false, false); } catch (e) {}
  f.addEventListener("input", function () { dirty = true; });
  window.onbeforeunload = function () { return dirty ? "" : undefined; };
  if ((mode == "reply" || mode == "replyall") && ed) { ed.focus(); caretStart(ed); } else f.to.focus();
}
function caretStart(ed) {
  var r = document.createRange(), t = ed.querySelector("font") || ed; r.setStart(t, 0); r.collapse(true);
  var s = getSelection(); s.removeAllRanges(); s.addRange(r); ed.scrollTop = 0;
}
function fmt(cmd, val) {
  if (val !== undefined) $("editor").focus();
  document.execCommand(cmd, false, val === undefined ? null : val); return false;
}
function sendMsg(action) {
  var f = document.forms.compose, ed = $("editor");
  if (ed) { f.html.value = ed.innerHTML; f.body.value = ed.innerText; }
  if (f.action.value !== undefined) f.elements["action"].value = action;
  dirty = false; f.submit(); return false;
}
function showFiles(i) { $("files").textContent = Array.from(i.files).map(function (x) { return x.name + " (" + Math.ceil(x.size / 1024) + " KB)"; }).join("; "); dirty = true; }
function toggleReceipt() { var f = document.forms.compose, on = f.receipt.value != "1"; f.receipt.value = on ? "1" : ""; $("rcpt").classList.toggle("on", on); return false; }
function insertSignature() { $("editor").focus(); document.execCommand("insertHTML", false, $("sig").innerHTML); return false; }

// Ordnerauswahl, Aufgaben ----------------------------------------------
var OWA_CHOSEN = null;
function pickFolder(a, raw) { document.querySelectorAll("a.sel").forEach(function (x) { x.classList.remove("sel"); }); a.classList.add("sel"); OWA_CHOSEN = raw; return false; }
function taskAction(act) {
  var ids = selectedIds();
  if (!ids.length) { alert("Wählen Sie zuerst ein Element aus."); return false; }
  if (act == "delete" && !confirm("Möchten Sie die ausgewählte Aufgabe löschen?")) return false;
  return post(OWA_PREFIX + "/task", { href: ids[0], action: act }, function () { location.reload(); });
}
if (window.name == "viewer") window.addEventListener("load", function () { try { parent.navbar.syncNav(); } catch (e) {} });
