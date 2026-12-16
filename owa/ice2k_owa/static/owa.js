// Outlook Web Access (ice2k) -- kleine Hilfsfunktionen, ohne Bibliotheken.

function owaOpen(url, name, w, h) {
  var x = Math.max(0, (screen.availWidth - w) / 2), y = Math.max(0, (screen.availHeight - h) / 2);
  var win = window.open(url, name || "_blank",
    "width=" + w + ",height=" + h + ",left=" + x + ",top=" + y + ",resizable=yes,scrollbars=yes,status=yes");
  if (win) win.focus();
  return false;
}
function openMsg(url) { return owaOpen(url, "", 680, 540); }
function openCompose(url) { return owaOpen(url, "", 780, 620); }
function openAppt(url) { return owaOpen(url, "", 720, 580); }
function openContact(url) { return owaOpen(url, "", 960, 800); }

// "Neu"-Menü
function toggleMenu(id, ev) {
  var m = document.getElementById(id);
  m.style.display = m.style.display == "block" ? "none" : "block";
  if (ev) { ev.cancelBubble = true; if (ev.stopPropagation) ev.stopPropagation(); }
  return false;
}
document.onclick = function () {
  var ms = document.getElementsByTagName("div");
  for (var i = 0; i < ms.length; i++) if (ms[i].className == "menu") ms[i].style.display = "none";
};

// Auswahl in Listen (Klick, Strg+Klick, Umschalt+Klick)
var owaSel = [], owaLast = -1;
function rowClick(row, ev) {
  ev = ev || window.event;
  var rows = row.parentNode.getElementsByTagName("tr"), idx = -1, i;
  for (i = 0; i < rows.length; i++) if (rows[i] == row) idx = i;
  if (ev.shiftKey && owaLast >= 0) {
    var a = Math.min(owaLast, idx), b = Math.max(owaLast, idx);
    for (i = 0; i < rows.length; i++) setSel(rows[i], i >= a && i <= b);
  } else if (ev.ctrlKey) {
    setSel(row, row.className.indexOf("sel") < 0);
    owaLast = idx;
  } else {
    for (i = 0; i < rows.length; i++) setSel(rows[i], rows[i] == row);
    owaLast = idx;
  }
  return false;
}
function setSel(row, on) {
  if (!row.getAttribute("data-id")) return;
  var c = row.className.replace(/ ?sel/g, "");
  row.className = on ? c + " sel" : c;
}
function selectedIds(container) {
  var el = document.getElementById(container || "items"), out = [];
  if (!el) return out;
  var rows = el.getElementsByTagName("*");
  for (var i = 0; i < rows.length; i++)
    if (rows[i].className && rows[i].className.indexOf("sel") >= 0 && rows[i].getAttribute("data-id"))
      out.push(rows[i].getAttribute("data-id"));
  return out;
}

// Aktionen in der Nachrichtenliste
function mailAction(act, target) {
  var ids = selectedIds();
  if (act != "empty" && act != "newfolder" && ids.length == 0) {
    alert("Wählen Sie zuerst ein Element aus.");
    return false;
  }
  if (act == "empty" && !confirm("Möchten Sie alle Elemente in diesem Ordner endgültig löschen?")) return false;
  var f = document.getElementById("actform");
  f.act.value = act;
  f.uids.value = ids.join(",");
  f.target.value = target || "";
  f.submit();
  return false;
}
function chooseFolder(op) {
  if (selectedIds().length == 0) { alert("Wählen Sie zuerst ein Element aus."); return false; }
  return owaOpen(OWA_PREFIX + "/choosefolder?op=" + op, "choose", 320, 420);
}
function replyTo(mode) {
  var ids = selectedIds();
  if (ids.length != 1) { alert("Wählen Sie genau eine Nachricht aus."); return false; }
  return openCompose(OWA_PREFIX + "/compose?mode=" + mode + "&f=" + encodeURIComponent(OWA_FOLDER) + "&uid=" + ids[0]);
}
function openSelected() {
  var ids = selectedIds();
  if (ids.length == 1) openMsg(OWA_PREFIX + "/msg?f=" + encodeURIComponent(OWA_FOLDER) + "&uid=" + ids[0]);
  return false;
}

// Nachricht verfassen
function setImportance(v) {
  var f = document.forms.compose, cur = f.importance.value;
  f.importance.value = cur == v ? "" : v;
  document.getElementById("imp_high").className = "tb" + (f.importance.value == "high" ? " on" : "");
  document.getElementById("imp_low").className = "tb" + (f.importance.value == "low" ? " on" : "");
  return false;
}
function checkNames() {
  var f = document.forms.compose, xhr;
  try { xhr = new XMLHttpRequest(); } catch (e) { xhr = new ActiveXObject("Microsoft.XMLHTTP"); }
  var body = "to=" + encodeURIComponent(f.to.value) + "&cc=" + encodeURIComponent(f.cc.value) +
    "&bcc=" + encodeURIComponent(f.bcc.value);
  xhr.open("POST", OWA_PREFIX + "/checknames", true);
  xhr.setRequestHeader("Content-Type", "application/x-www-form-urlencoded");
  xhr.onreadystatechange = function () {
    if (xhr.readyState != 4) return;
    if (xhr.status != 200) { alert("Die Namen konnten nicht überprüft werden."); return; }
    var r = eval("(" + xhr.responseText + ")");
    f.to.value = r.to; f.cc.value = r.cc; f.bcc.value = r.bcc;
    if (r.error) alert(r.error);
  };
  xhr.send(body);
  return false;
}
function addRecipient(field, text) {
  var el = document.forms.compose[field];
  el.value = el.value.replace(/[;\s]+$/, "");
  el.value += (el.value ? "; " : "") + text;
}

// Registerkarten (Termin, Kontakt)
function showTab(n, count) {
  for (var i = 1; i <= count; i++) {
    document.getElementById("page" + i).style.display = i == n ? "block" : "none";
    document.getElementById("tab" + i).className = "tab" + (i == n ? " on" : "");
  }
  return false;
}

// Auswahlfelder, die je Eintrag ein anderes verstecktes Feld zeigen
// (Telefonarten, Adresse geschäftlich/privat, E-Mail 1-3)
function switchField(sel, prefix, keys) {
  for (var i = 0; i < keys.length; i++) {
    var el = document.getElementById(prefix + keys[i]);
    if (el) el.style.display = sel.value == keys[i] ? "" : "none";
  }
}

function closeAndRefresh() {
  try {
    if (window.opener && !window.opener.closed) window.opener.location.reload();
  } catch (e) {}
  window.close();
}
