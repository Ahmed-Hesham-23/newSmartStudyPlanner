// ============================================================================
// HttpServer.cpp  —  REST bridge: web GUI <-> C++ Study Planner backend
//
// Endpoints:
//   GET  /api/status          — health check + logged-in user info
//   GET  /api/plan            — full plan (all sessions + topics)
//   GET  /api/topics          — flat topic list with subject info
//   GET  /api/stats           — PlannerStats numbers
//   POST /api/build-plan      — rebuild the plan from today
//   POST /api/mark-done       — body: {"topicId": N}
//   POST /api/undo-topic      — body: {"topicId": N}
//   POST /api/session-start   — body: {"sessionId": N}
//   POST /api/session-complete— body: {"sessionId": N, "actualHours": N, "focusScore": N}
//   POST /api/session-missed  — body: {"sessionId": N}
//   POST /api/session-undo    — body: {"sessionId": N}
//   POST /api/save-plan       — saves subjects/topics + schedule for this user
//   POST /api/load-plan       — restores subjects/topics + schedule for this user
//   POST /api/chat            — body: {"message": "..."}
//   POST /api/setup           — body: {"dailyHours": 6, "subjects": [...]}
//   GET  /                    — serves the embedded GUI HTML
// ============================================================================

#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00 // Require Windows 10 (fixes cpp-httplib error)
#endif

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include "HttpServer.h"
#include "Classes.h"
#include "Chatbot.h"
#include "Users.h"
#include "httplib.h"

#include <thread>
#include <sstream>
#include <ctime>
#include <cstring>
#include <string>
#include <stdexcept>
#include <cstdio>
#include <windows.h>

using namespace std;

// ── tiny JSON helpers ─────────────────────────────────────────────────────────

static string jsonEsc(const string& s) {
    string out;
    for (unsigned char c : s) {
        switch (c) {
            case '"':  out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n";  break;
            case '\r': out += "\\r";  break;
            case '\t': out += "\\t";  break;
            default:
                if (c < 0x20) { char b[8]; snprintf(b,sizeof(b),"\\u%04x",c); out+=b; }
                else out += (char)c;
        }
    }
    return out;
}

/*static*/ string HttpServer::jsonStr(const string& s) {
    return "\"" + jsonEsc(s) + "\"";
}

static string fmtTm(const tm& t) {
    char buf[20];
    strftime(buf, sizeof(buf), "%Y-%m-%d", &t);
    return buf;
}

static tm todayMidnight() {
    time_t now = time(nullptr);
    tm t{};
    tm* tmp = localtime(&now);
    if (tmp) t = *tmp;
    t.tm_hour = 0; t.tm_min = 0; t.tm_sec = 0; t.tm_isdst = -1;
    mktime(&t);
    return t;
}

static string parseJsonField(const string& body, const string& key) {
    string needle = "\"" + key + "\"";
    size_t pos = body.find(needle);
    if (pos == string::npos) return "";
    pos = body.find(':', pos);
    if (pos == string::npos) return "";
    pos++;
    while (pos < body.size() && (body[pos]==' '||body[pos]=='\t')) pos++;
    if (pos >= body.size()) return "";
    if (body[pos] == '"') {
        size_t start = pos + 1;
        size_t end = body.find('"', start);
        if (end == string::npos) return "";
        return body.substr(start, end - start);
    }
    size_t start = pos;
    while (pos < body.size() && body[pos] != ',' && body[pos] != '}' && body[pos] != ']') pos++;
    return body.substr(start, pos - start);
}

/*static*/ string HttpServer::cors(const string& json) {
    return json;
}

// ── The embedded GUI HTML ─────────────────────────────────────────────────────

static const char* GUI_HTML = R"RAW(<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="UTF-8"/>
<meta name="viewport" content="width=device-width, initial-scale=1.0"/>
<title>Smart Study Planner</title>
<link rel="icon" type="image/svg+xml" href="data:image/svg+xml,%3Csvg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 64 64'%3E%3Cdefs%3E%3ClinearGradient id='g' x1='0' y1='0' x2='1' y2='1'%3E%3Cstop offset='0' stop-color='%236366f1'/%3E%3Cstop offset='1' stop-color='%23a78bfa'/%3E%3C/linearGradient%3E%3C/defs%3E%3Crect width='64' height='64' rx='14' fill='url(%23g)'/%3E%3Cpath d='M32 12 L37 27 L52 32 L37 37 L32 52 L27 37 L12 32 L27 27 Z' fill='white'/%3E%3C/svg%3E"/>
<link rel="preconnect" href="https://fonts.googleapis.com"/>
<link rel="preconnect" href="https://fonts.gstatic.com" crossorigin/>
<link href="https://fonts.googleapis.com/css2?family=Inter:wght@300;400;500;600;700&family=JetBrains+Mono:wght@400;500&display=swap" rel="stylesheet"/>
<style>
/* ── Design Tokens ─────────────────────────────────────────────────────────── */
:root {
  color-scheme: dark;
  --void:       #070b12;
  --space:      #0d1421;
  --surface:    #111827;
  --surface2:   #1a2336;
  --surface3:   #222d40;
  --border:     #2a3650;
  --border2:    #374663;
  --indigo:     #6366f1;
  --indigo-dim: #4f52c9;
  --indigo-glow:#818cf8;
  --cyan:       #22d3ee;
  --emerald:    #10b981;
  --amber:      #f59e0b;
  --rose:       #f43f5e;
  --violet:     #a78bfa;
  --muted:      #64748b;
  --muted2:     #94a3b8;
  --text:       #e2e8f0;
  --text-dim:   #cbd5e1;
  --radius:     10px;
  --radius-lg:  16px;
  --font:       'Inter', system-ui, sans-serif;
  --mono:       'JetBrains Mono', 'Cascadia Code', monospace;
  --sidebar-w:  240px;
}

*, *::before, *::after { box-sizing: border-box; margin: 0; padding: 0; }

body {
  font-family: var(--font);
  background: var(--void);
  color: var(--text);
  display: flex;
  height: 100vh;
  overflow: hidden;
}

/* ── Custom Form Elements (Arrows & Spinners) ────────────────────────────── */
input[type=number]::-webkit-inner-spin-button,
input[type=number]::-webkit-outer-spin-button {
  -webkit-appearance: none;
  margin: 0;
}
input[type=number] { -moz-appearance: textfield; }

.num-wrap { position: relative; display: flex; align-items: center; width: 100%; }
.num-wrap input { flex: 1; padding-right: 28px !important; }
.num-controls {
  position: absolute; right: 6px; top: 50%; transform: translateY(-50%);
  display: flex; flex-direction: column; gap: 3px; z-index: 2;
}
.num-ctrl {
  background: var(--surface); border: 1px solid var(--border); border-radius: 4px;
  color: var(--muted2); cursor: pointer; padding: 0; width: 20px; height: 12px;
  display: flex; align-items: center; justify-content: center; transition: all .15s;
}
.num-ctrl:hover { color: var(--indigo-glow); border-color: var(--indigo); background: var(--surface2); }
.num-ctrl svg { width: 12px; height: 12px; stroke: currentColor; fill: none; stroke-width: 2.5; }

select.setup-input, select.filter-select {
  appearance: none; -webkit-appearance: none;
  background-image: url('data:image/svg+xml;utf8,<svg xmlns="http://www.w3.org/2000/svg" width="16" height="16" viewBox="0 0 24 24" fill="none" stroke="%2394a3b8" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><polyline points="6 9 12 15 18 9"></polyline></svg>');
  background-repeat: no-repeat;
  background-position: right 12px center;
  padding-right: 36px;
}

/* ── Sidebar ─────────────────────────────────────────────────────────────── */
#sidebar {
  width: var(--sidebar-w);
  min-width: var(--sidebar-w);
  background: var(--space);
  border-right: 1px solid var(--border);
  display: flex;
  flex-direction: column;
  position: sticky;
  top: 0;
  height: 100vh;
  overflow: hidden;
}

#constellation {
  position: absolute;
  inset: 0;
  pointer-events: none;
  opacity: .45;
}

.sidebar-content {
  position: relative;
  z-index: 1;
  display: flex;
  flex-direction: column;
  height: 100%;
  padding: 0 0 16px;
}

.brand {
  padding: 20px 20px 18px;
  border-bottom: 1px solid var(--border);
  margin-bottom: 10px;
}
.brand-logo {
  display: flex;
  align-items: center;
  gap: 10px;
  margin-bottom: 3px;
}
.brand-icon {
  width: 32px; height: 32px;
  background: linear-gradient(135deg, var(--indigo), var(--violet));
  border-radius: 8px;
  display: flex;
  align-items: center;
  justify-content: center;
  font-size: 16px;
  flex-shrink: 0;
  box-shadow: 0 0 16px rgba(99,102,241,.35);
}
.brand-name {
  font-size: 15px;
  font-weight: 700;
  color: var(--text);
  letter-spacing: -.3px;
}
.brand-name span { color: var(--indigo-glow); }
.brand-sub {
  font-size: 10.5px;
  color: var(--muted);
  font-family: var(--mono);
  letter-spacing: .5px;
}

.nav-section {
  font-size: 10px;
  font-weight: 600;
  color: var(--muted);
  letter-spacing: 1.2px;
  text-transform: uppercase;
  padding: 10px 20px 4px;
}

.nav-btn {
  background: none;
  border: none;
  color: var(--muted2);
  font-size: 13.5px;
  font-family: var(--font);
  cursor: pointer;
  padding: 9px 20px;
  text-align: left;
  display: flex;
  align-items: center;
  gap: 11px;
  transition: background .15s, color .15s;
  border-left: 2px solid transparent;
  position: relative;
}
.nav-btn:hover  { background: rgba(99,102,241,.07); color: var(--text); }
.nav-btn.active {
  background: rgba(99,102,241,.13);
  color: var(--indigo-glow);
  font-weight: 600;
  border-left-color: var(--indigo);
}
.nav-btn .ico {
  width: 20px;
  height: 20px;
  display: flex;
  align-items: center;
  justify-content: center;
  flex-shrink: 0;
}
.nav-btn svg { width: 16px; height: 16px; stroke: currentColor; fill: none; stroke-width: 2; stroke-linecap: round; stroke-linejoin: round; }

.nav-sep { height: 1px; background: var(--border); margin: 8px 16px; }

.nav-action {
  margin: 4px 12px 0;
  background: linear-gradient(135deg, var(--indigo-dim), var(--indigo));
  color: #fff;
  border: none;
  border-radius: 8px;
  padding: 9px 14px;
  font-size: 13px;
  font-weight: 600;
  font-family: var(--font);
  cursor: pointer;
  display: flex;
  align-items: center;
  gap: 8px;
  transition: opacity .15s, transform .1s;
  box-shadow: 0 2px 12px rgba(99,102,241,.3);
}
.nav-action:hover { opacity: .9; transform: translateY(-1px); }
.nav-action svg { width: 15px; height: 15px; stroke: currentColor; fill: none; stroke-width: 2.2; }

.user-pill {
  margin: auto 12px 0;
  background: var(--surface2);
  border: 1px solid var(--border);
  border-radius: var(--radius);
  padding: 11px 14px;
}
.user-pill-top {
  display: flex;
  align-items: center;
  gap: 10px;
  margin-bottom: 5px;
}
.user-avatar {
  width: 30px; height: 30px;
  border-radius: 50%;
  background: linear-gradient(135deg, var(--indigo), var(--violet));
  display: flex;
  align-items: center;
  justify-content: center;
  font-size: 13px;
  font-weight: 700;
  color: #fff;
  flex-shrink: 0;
}
.user-pill strong { color: var(--text); font-size: 13px; font-weight: 600; display: block; }
.user-pill-sub { font-size: 11px; color: var(--muted); font-family: var(--mono); }
.status-row {
  display: flex;
  align-items: center;
  gap: 6px;
  font-size: 11px;
  color: var(--muted);
}
.status-dot {
  width: 7px; height: 7px;
  border-radius: 50%;
  background: var(--rose);
  transition: background .4s;
  flex-shrink: 0;
}
.status-dot.ok { background: var(--emerald); box-shadow: 0 0 6px rgba(16,185,129,.5); }

/* ── Main area ────────────────────────────────────────────────────────────── */
#main {
  flex: 1;
  display: flex;
  flex-direction: column;
  overflow: hidden;
  min-width: 0;
}

/* ── Topbar ────────────────────────────────────────────────────────────────── */
#topbar {
  background: var(--surface);
  border-bottom: 1px solid var(--border);
  padding: 0 28px;
  height: 56px;
  display: flex;
  align-items: center;
  justify-content: space-between;
  gap: 16px;
  flex-shrink: 0;
}
#topbar h1 {
  font-size: 16px;
  font-weight: 600;
  color: var(--text);
  letter-spacing: -.2px;
}
.topbar-right {
  display: flex;
  align-items: center;
  gap: 18px;
  font-size: 12.5px;
  color: var(--muted);
}
.topbar-date {
  font-family: var(--mono);
  font-size: 11.5px;
  color: var(--muted2);
  background: var(--surface2);
  border: 1px solid var(--border);
  border-radius: 6px;
  padding: 4px 10px;
}
.conn-badge {
  display: flex;
  align-items: center;
  gap: 6px;
  font-size: 12px;
  color: var(--muted2);
}

/* ── Panels ────────────────────────────────────────────────────────────────── */
.panel {
  display: none;
  flex: 1;
  overflow-y: auto;
  padding: 26px 28px 32px;
  gap: 20px;
  flex-direction: column;
  scrollbar-width: thin;
  scrollbar-color: var(--border2) transparent;
}
.panel.active { display: flex; }
.panel-row { display: flex; gap: 18px; }
.panel-row > * { flex: 1; min-width: 0; }

/* ── Cards ────────────────────────────────────────────────────────────────── */
.card {
  background: var(--surface);
  border: 1px solid var(--border);
  border-radius: var(--radius-lg);
  padding: 20px 24px;
}
.card-hd {
  display: flex;
  align-items: center;
  justify-content: space-between;
  margin-bottom: 16px;
  gap: 12px;
}
.card-title {
  font-size: 12px;
  font-weight: 600;
  color: var(--muted2);
  text-transform: uppercase;
  letter-spacing: .8px;
}
.card-title-main {
  font-size: 15px;
  font-weight: 600;
  color: var(--text);
}

/* ── Stat grid ────────────────────────────────────────────────────────────── */
.stat-grid {
  display: grid;
  grid-template-columns: repeat(4, 1fr);
  gap: 14px;
}
.stat-card {
  background: var(--surface);
  border: 1px solid var(--border);
  border-radius: var(--radius-lg);
  padding: 18px 20px 16px;
  position: relative;
  overflow: hidden;
  transition: border-color .2s;
}
.stat-card:hover { border-color: var(--border2); }
.stat-card::before {
  content: '';
  position: absolute;
  top: 0; left: 0; right: 0;
  height: 2px;
  border-radius: var(--radius-lg) var(--radius-lg) 0 0;
}
.stat-card.indigo::before { background: linear-gradient(90deg,var(--indigo),var(--violet)); }
.stat-card.emerald::before { background: linear-gradient(90deg,var(--emerald),var(--cyan)); }
.stat-card.amber::before { background: linear-gradient(90deg,var(--amber),var(--rose)); }
.stat-card.violet::before { background: linear-gradient(90deg,var(--violet),var(--indigo)); }
.stat-label { font-size: 11.5px; color: var(--muted2); font-weight: 500; margin-bottom: 8px; }
.stat-value { font-size: 32px; font-weight: 700; color: var(--text); line-height: 1; margin-bottom: 6px; font-family: var(--mono); }
.stat-value.indigo  { color: var(--indigo-glow); }
.stat-value.emerald { color: var(--emerald); }
.stat-value.amber   { color: var(--amber); }
.stat-value.violet  { color: var(--violet); }
.stat-sub { font-size: 11.5px; color: var(--muted); }
.stat-icon {
  position: absolute;
  top: 14px; right: 16px;
  width: 34px; height: 34px;
  border-radius: 8px;
  display: flex;
  align-items: center;
  justify-content: center;
}
.stat-icon svg { width: 18px; height: 18px; stroke: currentColor; fill: none; stroke-width: 1.8; }
.stat-icon.indigo  { background: rgba(99,102,241,.15); color: var(--indigo-glow); }
.stat-icon.emerald { background: rgba(16,185,129,.12); color: var(--emerald); }
.stat-icon.amber   { background: rgba(245,158,11,.12); color: var(--amber); }
.stat-icon.violet  { background: rgba(167,139,250,.12); color: var(--violet); }

/* ── Progress bar ────────────────────────────────────────────────────────── */
.prog-track {
  background: var(--surface2);
  border-radius: 99px;
  height: 7px;
  overflow: hidden;
}
.prog-fill {
  height: 100%;
  border-radius: 99px;
  transition: width .6s cubic-bezier(.4,0,.2,1);
  background: linear-gradient(90deg, var(--indigo), var(--indigo-glow));
}
.prog-fill.emerald { background: linear-gradient(90deg, var(--emerald), var(--cyan)); }
.prog-fill.amber   { background: linear-gradient(90deg, var(--amber), var(--rose)); }

/* ── Subject bars ────────────────────────────────────────────────────────── */
.subject-row {
  display: flex;
  flex-direction: column;
  gap: 6px;
  padding: 12px 0;
  border-bottom: 1px solid var(--border);
}
.subject-row:last-child { border-bottom: none; padding-bottom: 0; }
.subject-row:first-child { padding-top: 0; }
.subject-meta {
  display: flex;
  justify-content: space-between;
  align-items: center;
  font-size: 13.5px;
}
.subject-name { font-weight: 500; color: var(--text); }
.subject-count { font-size: 12px; color: var(--muted2); font-family: var(--mono); }

/* ── Today session card ─────────────────────────────────────────────────── */
.today-card {
  background: linear-gradient(135deg, rgba(99,102,241,.08) 0%, rgba(167,139,250,.05) 100%);
  border: 1px solid rgba(99,102,241,.25);
  border-radius: var(--radius-lg);
  padding: 18px 22px;
}
.today-header {
  display: flex;
  justify-content: space-between;
  align-items: flex-start;
  margin-bottom: 14px;
}
.today-title { font-size: 14px; font-weight: 600; color: var(--text); }
.today-hours { font-size: 12px; color: var(--muted2); font-family: var(--mono); margin-top: 3px; }

/* ── Badges ──────────────────────────────────────────────────────────────── */
.badge {
  display: inline-flex;
  align-items: center;
  gap: 5px;
  font-size: 11px;
  font-weight: 600;
  padding: 3px 9px;
  border-radius: 99px;
  letter-spacing: .3px;
  white-space: nowrap;
}
.badge.planned  { background: rgba(99,102,241,.12); color: var(--indigo-glow); border: 1px solid rgba(99,102,241,.25); }
.badge.completed{ background: rgba(16,185,129,.12); color: var(--emerald);     border: 1px solid rgba(16,185,129,.25); }
.badge.missed   { background: rgba(244,63,94,.1);   color: var(--rose);        border: 1px solid rgba(244,63,94,.25); }
.badge.inprog   { background: rgba(245,158,11,.1);  color: var(--amber);       border: 1px solid rgba(245,158,11,.25); }
.badge.today-badge { background: rgba(34,211,238,.1); color: var(--cyan); border: 1px solid rgba(34,211,238,.25); }

/* ── Chips ───────────────────────────────────────────────────────────────── */
.chips { display: flex; flex-wrap: wrap; gap: 6px; }
.chip {
  font-size: 11.5px;
  padding: 3px 10px;
  border-radius: 6px;
  background: var(--surface2);
  border: 1px solid var(--border);
  color: var(--muted2);
  white-space: nowrap;
}
.chip.done { background: rgba(16,185,129,.1); border-color: rgba(16,185,129,.3); color: var(--emerald); }

/* ── Session list (plan panel) ──────────────────────────────────────────── */
.session-list { display: flex; flex-direction: column; gap: 10px; }
.sess-card {
  background: var(--surface);
  border: 1px solid var(--border);
  border-left: 3px solid var(--border2);
  border-radius: var(--radius);
  padding: 14px 18px;
  transition: border-left-color .15s, background .15s;
  cursor: default;
}
.sess-card:hover { background: var(--surface2); }
.sess-card.is-today { border-left-color: var(--cyan); }
.sess-card.is-missed { border-left-color: var(--rose); }
.sess-card.is-completed { border-left-color: var(--emerald); }
.sess-card.is-inprog { border-left-color: var(--amber); }
.sess-top {
  display: flex;
  justify-content: space-between;
  align-items: flex-start;
  margin-bottom: 10px;
}
.sess-date-row { display: flex; align-items: center; gap: 10px; }
.sess-num { font-size: 11px; color: var(--muted); font-family: var(--mono); }
.sess-date { font-size: 14px; font-weight: 600; color: var(--text); }
.sess-hours { font-size: 12px; color: var(--muted2); font-family: var(--mono); }

/* ── Topics table ────────────────────────────────────────────────────────── */
.tbl-wrap { overflow-x: auto; }
table { width: 100%; border-collapse: collapse; font-size: 13.5px; }
thead tr { border-bottom: 1px solid var(--border2); }
th {
  text-align: left;
  padding: 10px 14px;
  font-size: 11px;
  color: var(--muted2);
  font-weight: 600;
  text-transform: uppercase;
  letter-spacing: .7px;
  white-space: nowrap;
}
tbody tr { border-bottom: 1px solid var(--border); transition: background .1s; }
tbody tr:hover { background: var(--surface2); }
td { padding: 11px 14px; }
td.topic-name-cell strong { font-size: 14px; font-weight: 500; color: var(--text); }
td.topic-name-cell .tn-sub { font-size: 11.5px; color: var(--muted); margin-top: 1px; }
.diff-bar {
  display: flex;
  gap: 3px;
  align-items: center;
}
.diff-pip {
  width: 8px; height: 8px;
  border-radius: 2px;
  background: var(--border2);
}
.diff-pip.lit { background: currentColor; }
.diff-1 { color: var(--emerald); }
.diff-2 { color: var(--cyan); }
.diff-3 { color: var(--amber); }
.diff-4 { color: var(--rose); }
.diff-5 { color: #ff3d6e; }
.hours-tag {
  font-family: var(--mono);
  font-size: 12.5px;
  color: var(--muted2);
  background: var(--surface2);
  border: 1px solid var(--border);
  border-radius: 5px;
  padding: 2px 8px;
  display: inline-block;
}
.done-row td { opacity: .55; }
.done-row td.topic-name-cell { opacity: 1; }
.done-row td.topic-name-cell strong { text-decoration: line-through; color: var(--muted); }

/* ── Action buttons ─────────────────────────────────────────────────────── */
.btn {
  display: inline-flex;
  align-items: center;
  gap: 7px;
  background: var(--indigo);
  color: #fff;
  border: none;
  border-radius: 8px;
  padding: 8px 16px;
  font-size: 13px;
  font-weight: 600;
  font-family: var(--font);
  cursor: pointer;
  transition: opacity .15s, transform .1s;
  white-space: nowrap;
}
.btn:hover { opacity: .88; transform: translateY(-1px); }
.btn:active { transform: translateY(0); }
.btn.sm { padding: 5px 12px; font-size: 12px; }
.btn.ghost {
  background: var(--surface2);
  color: var(--text-dim);
  border: 1px solid var(--border2);
}
.btn.ghost:hover { border-color: var(--indigo); color: var(--indigo-glow); }
.btn.emerald-btn { background: var(--emerald); color: #000; }
.btn.rose-btn { background: var(--rose); }
.btn.full { width: 100%; justify-content: center; }
.btn svg { width: 14px; height: 14px; stroke: currentColor; fill: none; stroke-width: 2.2; }

.mark-btn {
  background: var(--surface2);
  border: 1px solid var(--border2);
  color: var(--muted2);
  border-radius: 6px;
  padding: 5px 12px;
  font-size: 12px;
  font-family: var(--font);
  cursor: pointer;
  transition: all .15s;
  display: inline-flex;
  align-items: center;
  gap: 5px;
}
.mark-btn:hover:not(:disabled) { border-color: var(--emerald); color: var(--emerald); background: rgba(16,185,129,.07); }
.mark-btn.done { border-color: rgba(16,185,129,.4); color: var(--emerald); background: rgba(16,185,129,.07); cursor: default; }
.mark-btn svg { width: 12px; height: 12px; stroke: currentColor; fill: none; stroke-width: 2.5; }

/* ── Search / filter bar ────────────────────────────────────────────────── */
.filter-bar {
  display: flex;
  gap: 10px;
  align-items: center;
  flex-wrap: wrap;
}
.search-input {
  flex: 1;
  min-width: 180px;
  background: var(--surface2);
  border: 1px solid var(--border);
  color: var(--text);
  border-radius: 8px;
  padding: 9px 14px;
  font-size: 13.5px;
  font-family: var(--font);
  outline: none;
  transition: border-color .15s;
}
.search-input:focus { border-color: var(--indigo); }
.search-input::placeholder { color: var(--muted); }

/* ── AI Chat panel ───────────────────────────────────────────────────────── */
#panel-chat {
  padding: 0 !important;
  overflow: hidden !important;
}
.chat-layout {
  display: flex;
  flex-direction: column;
  height: calc(100vh - 56px);
  padding: 24px 28px;
  gap: 0;
}
.chat-header {
  display: flex;
  align-items: center;
  justify-content: space-between;
  margin-bottom: 16px;
}
.chat-header-left {
  display: flex;
  align-items: center;
  gap: 12px;
}
.ai-avatar {
  width: 38px; height: 38px;
  border-radius: 50%;
  background: linear-gradient(135deg, var(--violet), var(--indigo));
  display: flex;
  align-items: center;
  justify-content: center;
  font-size: 18px;
  box-shadow: 0 0 16px rgba(167,139,250,.3);
  flex-shrink: 0;
}
.chat-header-info .title { font-size: 15px; font-weight: 600; color: var(--text); }
.chat-header-info .sub   { font-size: 11.5px; color: var(--muted2); }
.chat-status { font-size: 12px; color: var(--muted); display: flex; align-items: center; gap: 6px; }
.chat-status .dot { width: 6px; height: 6px; border-radius: 50%; background: var(--emerald); }
.chat-status .dot.thinking { background: var(--amber); animation: pulse 1s infinite; }
@keyframes pulse { 0%,100%{opacity:1} 50%{opacity:.4} }

#chat-messages {
  flex: 1;
  overflow-y: auto;
  display: flex;
  flex-direction: column;
  gap: 16px;
  padding: 4px 4px 16px;
  scroll-behavior: smooth;
}
#chat-messages::-webkit-scrollbar { width: 5px; }
#chat-messages::-webkit-scrollbar-track { background: transparent; }
#chat-messages::-webkit-scrollbar-thumb { background: var(--border2); border-radius: 99px; }

.msg-wrap { display: flex; gap: 10px; align-items: flex-start; }
.msg-wrap.user { flex-direction: row-reverse; }
.msg-avatar {
  width: 28px; height: 28px;
  border-radius: 50%;
  flex-shrink: 0;
  display: flex;
  align-items: center;
  justify-content: center;
  font-size: 13px;
  margin-top: 2px;
}
.msg-avatar.ai-av { background: linear-gradient(135deg, var(--violet), var(--indigo)); }
.msg-avatar.user-av { background: linear-gradient(135deg, var(--indigo), var(--cyan)); font-size: 11px; font-weight: 700; }
.msg-bubble {
  max-width: 72%;
  line-height: 1.65;
  font-size: 14px;
  padding: 12px 16px;
  border-radius: 4px 16px 16px 16px;
  white-space: pre-wrap;
  word-break: break-word;
}
.msg-wrap.user .msg-bubble {
  background: linear-gradient(135deg, var(--indigo-dim), var(--indigo));
  color: #fff;
  border-radius: 16px 4px 16px 16px;
}
.msg-wrap.ai .msg-bubble {
  background: var(--surface2);
  border: 1px solid var(--border);
  color: var(--text);
}
.msg-wrap.ai .msg-bubble.typing-bubble { color: var(--muted); font-style: italic; }
.typing-dots { display: inline-flex; gap: 4px; align-items: center; }
.typing-dots span {
  width: 6px; height: 6px;
  border-radius: 50%;
  background: var(--muted2);
  animation: bounce .9s infinite;
}
.typing-dots span:nth-child(2) { animation-delay: .15s; }
.typing-dots span:nth-child(3) { animation-delay: .3s; }
@keyframes bounce { 0%,80%,100%{transform:translateY(0)} 40%{transform:translateY(-5px)} }

#chat-input-area {
  border-top: 1px solid var(--border);
  padding-top: 14px;
  display: flex;
  gap: 10px;
  align-items: flex-end;
}
#chat-input {
  flex: 1;
  background: var(--surface2);
  border: 1px solid var(--border);
  border-radius: 12px;
  color: var(--text);
  font-size: 14px;
  font-family: var(--font);
  padding: 11px 16px;
  resize: none;
  outline: none;
  max-height: 140px;
  line-height: 1.5;
  transition: border-color .15s;
}
#chat-input:focus { border-color: var(--indigo); }
#chat-input::placeholder { color: var(--muted); }
.chat-send-btn {
  width: 42px; height: 42px;
  border-radius: 10px;
  background: var(--indigo);
  border: none;
  color: #fff;
  cursor: pointer;
  display: flex;
  align-items: center;
  justify-content: center;
  flex-shrink: 0;
  transition: opacity .15s, transform .1s;
  box-shadow: 0 2px 10px rgba(99,102,241,.3);
}
.chat-send-btn:hover { opacity: .88; transform: translateY(-1px); }
.chat-send-btn svg { width: 18px; height: 18px; stroke: currentColor; fill: none; stroke-width: 2.2; }

/* ── Stats panel ────────────────────────────────────────────────────────── */
.stats-grid-2 {
  display: grid;
  grid-template-columns: repeat(2, 1fr);
  gap: 14px;
}
.mini-stat {
  background: var(--surface2);
  border: 1px solid var(--border);
  border-radius: var(--radius);
  padding: 14px 16px;
}
.mini-stat .label { font-size: 11.5px; color: var(--muted2); margin-bottom: 5px; }
.mini-stat .val { font-size: 22px; font-weight: 700; color: var(--text); font-family: var(--mono); }

/* ── Toast ───────────────────────────────────────────────────────────────── */
#toast {
  position: fixed;
  bottom: 24px;
  right: 24px;
  background: var(--surface2);
  border: 1px solid var(--border);
  border-radius: 10px;
  padding: 12px 18px 12px 14px;
  font-size: 13.5px;
  opacity: 0;
  transform: translateY(8px) scale(.97);
  transition: all .22s cubic-bezier(.4,0,.2,1);
  pointer-events: none;
  z-index: 9999;
  max-width: 340px;
  display: flex;
  align-items: center;
  gap: 10px;
  box-shadow: 0 8px 32px rgba(0,0,0,.4);
}
#toast.show { opacity: 1; transform: translateY(0) scale(1); }
#toast.ok  { border-color: rgba(16,185,129,.4); }
#toast.err { border-color: rgba(244,63,94,.4); }
#toast .toast-icon { width: 18px; height: 18px; flex-shrink: 0; }

/* ── Spinner ─────────────────────────────────────────────────────────────── */
.spin {
  display: inline-block;
  width: 15px; height: 15px;
  border: 2px solid var(--border2);
  border-top-color: var(--indigo-glow);
  border-radius: 50%;
  animation: spin .65s linear infinite;
  flex-shrink: 0;
}
@keyframes spin { to { transform: rotate(360deg); } }

/* ── Empty state ─────────────────────────────────────────────────────────── */
.empty-state {
  display: flex;
  flex-direction: column;
  align-items: center;
  justify-content: center;
  padding: 48px 24px;
  text-align: center;
  gap: 10px;
}
.empty-state svg { width: 36px; height: 36px; stroke: var(--muted); fill: none; stroke-width: 1.5; opacity: .5; }
.empty-state p { font-size: 13.5px; color: var(--muted); max-width: 260px; line-height: 1.6; }

/* ── Scrollbar ───────────────────────────────────────────────────────────── */
.panel::-webkit-scrollbar { width: 8px; }
.panel::-webkit-scrollbar-track { background: transparent; }
.panel::-webkit-scrollbar-thumb { background: var(--border2); border-radius: 99px; }
.panel::-webkit-scrollbar-thumb:hover { background: var(--muted2); }

/* ── Graph container scrollbar ───────────────────────────────────────────── */
#graph-container::-webkit-scrollbar { width: 6px; height: 6px; }
#graph-container::-webkit-scrollbar-track { background: transparent; }
#graph-container::-webkit-scrollbar-thumb { background: var(--border2); border-radius: 99px; }

/* ── Graph topic detail scrollbar ───────────────────────────────────────── */
#graph-topic-detail::-webkit-scrollbar { width: 7px; }
#graph-topic-detail::-webkit-scrollbar-track { background: transparent; }
#graph-topic-detail::-webkit-scrollbar-thumb { background: var(--border2); border-radius: 99px; }
#graph-topic-detail::-webkit-scrollbar-thumb:hover { background: var(--muted2); }

/* ── Auth Overlay (Login / Register) ──────────────────────────────────────── */
.auth-overlay {
  position: fixed;
  inset: 0;
  background: var(--void);
  z-index: 9500;
  display: flex;
  align-items: center;
  justify-content: center;
  padding: 24px;
}
.auth-overlay.hidden { display: none; }
.auth-card {
  background: var(--surface);
  border: 1px solid var(--border2);
  border-radius: 20px;
  width: 100%;
  max-width: 420px;
  padding: 36px 36px 32px;
  box-shadow: 0 32px 80px rgba(0,0,0,.6), 0 0 0 1px rgba(99,102,241,.12);
}
.auth-brand {
  display: flex;
  align-items: center;
  gap: 12px;
  margin-bottom: 28px;
}
.auth-brand-icon {
  width: 42px; height: 42px;
  background: linear-gradient(135deg, var(--indigo), var(--violet));
  border-radius: 10px;
  display: flex; align-items: center; justify-content: center;
  font-size: 20px;
  box-shadow: 0 0 20px rgba(99,102,241,.4);
  flex-shrink: 0;
}
.auth-brand-title { font-size: 18px; font-weight: 700; color: var(--text); letter-spacing: -.3px; }
.auth-brand-sub   { font-size: 11.5px; color: var(--muted); margin-top: 1px; font-family: var(--mono); }
.auth-tabs {
  display: flex;
  border-bottom: 1px solid var(--border);
  margin-bottom: 24px;
  gap: 0;
}
.auth-tab {
  flex: 1;
  background: none;
  border: none;
  border-bottom: 2px solid transparent;
  color: var(--muted2);
  font-size: 13.5px;
  font-weight: 600;
  font-family: var(--font);
  padding: 10px 0 12px;
  cursor: pointer;
  transition: color .15s, border-color .15s;
  margin-bottom: -1px;
}
.auth-tab.active { color: var(--indigo-glow); border-bottom-color: var(--indigo); }
.auth-tab:hover:not(.active) { color: var(--text-dim); }
.auth-form { display: flex; flex-direction: column; gap: 14px; }
.auth-form.hidden { display: none; }
.auth-field { display: flex; flex-direction: column; gap: 6px; }
.auth-field label { font-size: 12px; font-weight: 600; color: var(--muted2); }
.auth-input {
  background: var(--surface2);
  border: 1px solid var(--border);
  color: var(--text);
  border-radius: 9px;
  padding: 11px 14px;
  font-size: 14px;
  font-family: var(--font);
  outline: none;
  transition: border-color .15s;
}
.auth-input:focus { border-color: var(--indigo); }
.auth-input::placeholder { color: var(--muted); }
.pw-wrap { position: relative; display: flex; align-items: center; width: 100%; }
.pw-wrap .auth-input { flex: 1; padding-right: 40px !important; width: 100%; }
.pw-toggle {
  position: absolute; right: 4px; top: 50%; transform: translateY(-50%);
  background: transparent; border: none; cursor: pointer; padding: 6px;
  display: flex; align-items: center; justify-content: center;
  color: var(--muted2); border-radius: 6px; transition: color .15s, background .15s;
}
.pw-toggle:hover { color: var(--indigo-glow); background: var(--surface3, rgba(255,255,255,.05)); }
.pw-toggle svg { width: 17px; height: 17px; stroke: currentColor; fill: none; stroke-width: 2; }
.pw-toggle .pw-eye-off { display: none; }
.pw-toggle.showing .pw-eye { display: none; }
.pw-toggle.showing .pw-eye-off { display: block; }
.auth-err {
  font-size: 12.5px;
  color: var(--rose);
  background: rgba(244,63,94,.08);
  border: 1px solid rgba(244,63,94,.2);
  border-radius: 7px;
  padding: 9px 12px;
  display: none;
}
.auth-err.show { display: block; }
.auth-submit {
  margin-top: 4px;
  background: linear-gradient(135deg, var(--indigo-dim), var(--indigo));
  color: #fff;
  border: none;
  border-radius: 9px;
  padding: 12px 20px;
  font-size: 14px;
  font-weight: 600;
  font-family: var(--font);
  cursor: pointer;
  display: flex;
  align-items: center;
  justify-content: center;
  gap: 8px;
  transition: opacity .15s, transform .1s;
  box-shadow: 0 4px 16px rgba(99,102,241,.35);
}
.auth-submit:hover:not(:disabled) { opacity: .9; transform: translateY(-1px); }
.auth-submit:disabled { opacity: .6; cursor: not-allowed; transform: none; }

/* ── Setup Wizard ─────────────────────────────────────────────────────────── */
.setup-overlay {
  position: fixed;
  inset: 0;
  background: rgba(7,11,18,.92);
  backdrop-filter: blur(6px);
  z-index: 8000;
  display: flex;
  align-items: center;
  justify-content: center;
  padding: 24px;
}
.setup-overlay.hidden { display: none; }
.setup-modal {
  background: var(--surface);
  border: 1px solid var(--border2);
  border-radius: 20px;
  width: 100%;
  max-width: 660px;
  max-height: 88vh;
  overflow: hidden;
  box-shadow: 0 32px 80px rgba(0,0,0,.6), 0 0 0 1px rgba(99,102,241,.12);
  display: flex;
  flex-direction: column;
}

.setup-header {
  padding: 28px 32px 22px;
  border-bottom: 1px solid var(--border);
  flex-shrink: 0;
}
.setup-logo {
  display: flex;
  align-items: center;
  gap: 12px;
  margin-bottom: 8px;
}
.setup-logo-icon {
  width: 40px; height: 40px;
  background: linear-gradient(135deg, var(--indigo), var(--violet));
  border-radius: 10px;
  display: flex;
  align-items: center;
  justify-content: center;
  font-size: 20px;
  box-shadow: 0 0 20px rgba(99,102,241,.4);
}
.setup-title { font-size: 20px; font-weight: 700; color: var(--text); letter-spacing: -.4px; }
.setup-sub { font-size: 13px; color: var(--muted2); margin-top: 2px; }

.setup-step-indicator {
  display: flex;
  align-items: center;
  gap: 0;
  padding: 18px 32px;
  border-bottom: 1px solid var(--border);
  flex-shrink: 0;
}
.step-dot {
  width: 28px; height: 28px;
  border-radius: 50%;
  display: flex;
  align-items: center;
  justify-content: center;
  font-size: 12px;
  font-weight: 700;
  background: var(--surface2);
  border: 2px solid var(--border2);
  color: var(--muted);
  flex-shrink: 0;
  transition: all .25s;
}
.step-dot.active { background: var(--indigo); border-color: var(--indigo); color: #fff; box-shadow: 0 0 12px rgba(99,102,241,.4); }
.step-dot.done { background: var(--emerald); border-color: var(--emerald); color: #fff; }
.step-line { flex: 1; height: 2px; background: var(--border); margin: 0 6px; transition: background .25s; }
.step-line.done { background: var(--emerald); }

.setup-body {
  padding: 28px 32px;
  flex: 1;
  overflow-y: auto;
}
.setup-body::-webkit-scrollbar { width: 5px; }
.setup-body::-webkit-scrollbar-thumb { background: var(--border2); border-radius: 99px; }

.setup-footer { padding: 16px 32px 28px; display: flex; gap: 10px; justify-content: flex-end; flex-shrink: 0; }

.setup-step { display: none; flex-direction: column; gap: 20px; }
.setup-step.active { display: flex; }

/* The fix for the overlapping text bug is here - removed margin-top: -14px */
.field-label { font-size: 12px; font-weight: 600; color: var(--muted2); text-transform: uppercase; letter-spacing: .7px; margin-bottom: 4px; }
.field-desc { font-size: 12.5px; color: var(--muted); margin-bottom: 12px; line-height: 1.4; }

.setup-input {
  width: 100%;
  background: var(--surface2);
  border: 1px solid var(--border);
  color: var(--text);
  border-radius: 10px;
  padding: 11px 16px;
  font-size: 14px;
  font-family: var(--font);
  outline: none;
  transition: border-color .15s, box-shadow .15s;
}
.setup-input:focus { border-color: var(--indigo); box-shadow: 0 0 0 3px rgba(99,102,241,.12); }
.setup-input::placeholder { color: var(--muted); }
.setup-row { display: grid; grid-template-columns: 1fr 1fr; gap: 14px; }

.subj-card {
  background: var(--surface2);
  border: 1px solid var(--border);
  border-radius: var(--radius);
  padding: 16px 18px;
  display: flex;
  flex-direction: column;
  gap: 10px;
}
.subj-card-header {
  display: flex;
  align-items: center;
  justify-content: space-between;
}
.subj-card-title { font-size: 13px; font-weight: 600; color: var(--text); }
.remove-subj-btn {
  background: none;
  border: none;
  color: var(--muted);
  cursor: pointer;
  padding: 4px;
  border-radius: 6px;
  display: flex;
  align-items: center;
  transition: color .15s, background .15s;
}
.remove-subj-btn:hover { color: var(--rose); background: rgba(244,63,94,.1); }
.remove-subj-btn svg { width: 15px; height: 15px; stroke: currentColor; fill: none; stroke-width: 2; }

.topic-row {
  display: grid;
  grid-template-columns: 2fr 1fr 1fr 1.5fr 32px;
  gap: 8px;
  align-items: center;
}
.topic-row-header { font-size: 10.5px; color: var(--muted); font-weight: 600; letter-spacing: .5px; text-transform: uppercase; }
.add-topic-btn {
  background: none;
  border: 1px dashed var(--border2);
  color: var(--muted2);
  border-radius: 8px;
  padding: 8px;
  font-size: 13px;
  font-family: var(--font);
  cursor: pointer;
  width: 100%;
  text-align: center;
  transition: all .15s;
}
.add-topic-btn:hover { border-color: var(--indigo); color: var(--indigo-glow); background: rgba(99,102,241,.06); }
.add-subj-btn {
  background: none;
  border: 1px dashed var(--border2);
  color: var(--muted2);
  border-radius: 10px;
  padding: 12px;
  font-size: 13.5px;
  font-family: var(--font);
  cursor: pointer;
  width: 100%;
  text-align: center;
  transition: all .15s;
  display: flex;
  align-items: center;
  justify-content: center;
  gap: 7px;
}
.add-subj-btn:hover { border-color: var(--indigo); color: var(--indigo-glow); background: rgba(99,102,241,.06); }
.add-subj-btn svg { width: 14px; height: 14px; stroke: currentColor; fill: none; stroke-width: 2.2; }

.del-row-btn {
  background: none; border: none; color: var(--muted); cursor: pointer;
  padding: 4px; border-radius: 5px; display: flex; align-items: center; transition: color .15s;
}
.del-row-btn:hover { color: var(--rose); }
.del-row-btn svg { width: 13px; height: 13px; stroke: currentColor; fill: none; stroke-width: 2.2; }

.review-section { display: flex; flex-direction: column; gap: 12px; }
.review-subj {
  background: var(--surface2);
  border: 1px solid var(--border);
  border-radius: var(--radius);
  padding: 14px 16px;
}
.review-subj-title { font-size: 13.5px; font-weight: 600; color: var(--text); margin-bottom: 8px; display: flex; justify-content: space-between; }
.review-subj-exam { font-size: 11.5px; color: var(--muted2); font-family: var(--mono); }
.review-topic { font-size: 12.5px; color: var(--muted2); padding: 3px 0; border-bottom: 1px solid var(--border); display: flex; justify-content: space-between; }
.review-topic:last-child { border-bottom: none; }
.review-topic-name { color: var(--text-dim); }

.setup-error {
  background: rgba(244,63,94,.08);
  border: 1px solid rgba(244,63,94,.3);
  border-radius: 8px;
  padding: 10px 14px;
  font-size: 13px;
  color: var(--rose);
  display: none;
}
.setup-error.show { display: block; }

/* ── Load Plan Modal ─────────────────────────────────────────────────────── */
.modal-overlay {
  position: fixed; inset: 0;
  background: rgba(7,11,18,.85);
  backdrop-filter: blur(4px);
  z-index: 8500;
  display: flex; align-items: center; justify-content: center; padding: 24px;
}
.modal-overlay.hidden { display: none; }
.modal-card {
  background: var(--surface);
  border: 1px solid var(--border2);
  border-radius: 16px;
  width: 100%; max-width: 440px;
  padding: 28px 28px 24px;
  box-shadow: 0 24px 60px rgba(0,0,0,.5);
}
.modal-title { font-size: 16px; font-weight: 700; color: var(--text); margin-bottom: 6px; }
.modal-sub   { font-size: 12.5px; color: var(--muted2); margin-bottom: 20px; }
.modal-footer { display: flex; gap: 10px; justify-content: flex-end; margin-top: 20px; }

/* ── Prereq dropdown ────────────────────────────────────────────────────── */
.prereq-dropdown-wrap { position: relative; }
.prereq-trigger {
  width: 100%;
  background: var(--surface2);
  border: 1px solid var(--border);
  color: var(--text);
  border-radius: 10px;
  padding: 8px 10px;
  font-size: 12px;
  font-family: var(--font);
  cursor: pointer;
  text-align: left;
  white-space: nowrap;
  overflow: hidden;
  text-overflow: ellipsis;
  transition: border-color .15s;
}
.prereq-trigger:focus, .prereq-trigger:hover { border-color: var(--indigo); outline: none; }
.prereq-panel {
  position: absolute;
  top: calc(100% + 4px);
  left: 0; right: 0;
  background: var(--surface2);
  border: 1px solid var(--indigo);
  border-radius: 10px;
  z-index: 500;
  max-height: 180px;
  overflow-y: auto;
  display: none;
  padding: 6px 0;
  box-shadow: 0 8px 24px rgba(0,0,0,.4);
}
.prereq-panel.open { display: block; }
.prereq-panel::-webkit-scrollbar { width: 4px; }
.prereq-panel::-webkit-scrollbar-thumb { background: var(--border2); border-radius: 99px; }
.prereq-option {
  display: flex; align-items: center; gap: 8px;
  padding: 7px 12px;
  font-size: 12.5px;
  color: var(--muted2);
  cursor: pointer;
  transition: background .12s, color .12s;
}
.prereq-option:hover { background: rgba(99,102,241,.1); color: var(--text); }
.prereq-option input[type=checkbox] { accent-color: var(--indigo); width: 13px; height: 13px; flex-shrink: 0; }
.prereq-empty { padding: 10px 12px; font-size: 12px; color: var(--muted); font-style: italic; }

/* ── Responsive ──────────────────────────────────────────────────────────── */
@media (max-width: 900px) {
  .stat-grid { grid-template-columns: repeat(2,1fr); }
  .panel-row { flex-direction: column; }
}

/* Extended the breakpoint to 768px for better handling on medium displays */
@media (max-width: 768px) {
  #sidebar { display: none; }
  .stat-grid { grid-template-columns: 1fr 1fr; }

  .auth-card { padding: 24px 20px; border-radius: 16px; margin: 0 10px; }

  .setup-modal { height: 95vh; max-height: 95vh; margin: 0 10px; border-radius: 16px; }
  .setup-header { padding: 20px 20px 16px; }
  .setup-step-indicator { padding: 12px 20px; }
  .setup-body { padding: 20px; }
  .setup-footer { padding: 16px 20px 20px; }
  .setup-row { grid-template-columns: 1fr; gap: 14px; }

  .topic-row {
    grid-template-columns: 1fr 1fr;
    gap: 12px;
    background: var(--surface);
    padding: 14px;
    border-radius: 8px;
    margin-bottom: 12px;
    border: 1px solid var(--border);
  }
  .topic-row-header { display: none; }
  .topic-row > .setup-input[type="text"],
  .topic-row > .prereq-dropdown-wrap { grid-column: span 2; }
  .topic-row > .del-row-btn {
    grid-column: span 2;
    justify-content: center;
    background: rgba(244,63,94,.08);
    color: var(--rose);
    padding: 8px;
    width: 100%;
  }
  .topic-row > .del-row-btn:hover { background: rgba(244,63,94,.16); }
}
</style>
</head>
<body>

<nav id="sidebar">
  <canvas id="constellation"></canvas>
  <div class="sidebar-content">
    <div class="brand">
      <div class="brand-logo">
        <div class="brand-icon">✦</div>
        <div>
          <div class="brand-name">Study<span>Planner</span></div>
        </div>
      </div>
      <div class="brand-sub">SMART SCHEDULER v2</div>
    </div>

    <div class="nav-section">Navigate</div>
    <button class="nav-btn active" onclick="switchPanel('dashboard')" id="nav-dashboard">
      <span class="ico"><svg viewBox="0 0 24 24"><rect x="3" y="3" width="7" height="7" rx="1"/><rect x="14" y="3" width="7" height="7" rx="1"/><rect x="3" y="14" width="7" height="7" rx="1"/><rect x="14" y="14" width="7" height="7" rx="1"/></svg></span>
      Dashboard
    </button>
    <button class="nav-btn" onclick="switchPanel('plan')" id="nav-plan">
      <span class="ico"><svg viewBox="0 0 24 24"><rect x="3" y="4" width="18" height="18" rx="2"/><line x1="16" y1="2" x2="16" y2="6"/><line x1="8" y1="2" x2="8" y2="6"/><line x1="3" y1="10" x2="21" y2="10"/></svg></span>
      Study Plan
    </button>
    <button class="nav-btn" onclick="switchPanel('topics')" id="nav-topics">
      <span class="ico"><svg viewBox="0 0 24 24"><path d="M4 19.5A2.5 2.5 0 0 1 6.5 17H20"/><path d="M6.5 2H20v20H6.5A2.5 2.5 0 0 1 4 19.5v-15A2.5 2.5 0 0 1 6.5 2z"/></svg></span>
      Topics
    </button>
    <button class="nav-btn" onclick="switchPanel('stats')" id="nav-stats">
      <span class="ico"><svg viewBox="0 0 24 24"><line x1="18" y1="20" x2="18" y2="10"/><line x1="12" y1="20" x2="12" y2="4"/><line x1="6" y1="20" x2="6" y2="14"/></svg></span>
      Statistics
    </button>
    <button class="nav-btn" onclick="switchPanel('graph')" id="nav-graph">
      <span class="ico"><svg viewBox="0 0 24 24"><circle cx="18" cy="5" r="3"/><circle cx="6" cy="12" r="3"/><circle cx="18" cy="19" r="3"/><line x1="8.59" y1="13.51" x2="15.42" y2="17.49"/><line x1="15.41" y1="6.51" x2="8.59" y2="10.49"/></svg></span>
      Dependency Graph
    </button>
    <button class="nav-btn" onclick="switchPanel('account')" id="nav-account">
      <span class="ico"><svg viewBox="0 0 24 24"><path d="M20 21v-2a4 4 0 0 0-4-4H8a4 4 0 0 0-4 4v2"/><circle cx="12" cy="7" r="4"/></svg></span>
      Account
    </button>
    <button class="nav-btn" onclick="switchPanel('chat')" id="nav-chat">
      <span class="ico"><svg viewBox="0 0 24 24"><path d="M21 15a2 2 0 0 1-2 2H7l-4 4V5a2 2 0 0 1 2-2h14a2 2 0 0 1 2 2z"/></svg></span>
      AI Assistant
    </button>

    <div class="nav-sep"></div>

    <button class="nav-action" onclick="buildPlan()">
      <svg viewBox="0 0 24 24"><polyline points="23 4 23 10 17 10"/><path d="M20.49 15a9 9 0 1 1-2.12-9.36L23 10"/></svg>
      Rebuild Plan
    </button>
    <div style="display:flex;gap:6px;margin:4px 12px 0">
      <button class="nav-action" onclick="savePlan()" style="flex:1;background:linear-gradient(135deg,#0f766e,#0d9488);box-shadow:0 2px 12px rgba(13,148,136,.3);" title="Save current plan to file">
        <svg viewBox="0 0 24 24"><path d="M19 21H5a2 2 0 0 1-2-2V5a2 2 0 0 1 2-2h11l5 5v11a2 2 0 0 1-2 2z"/><polyline points="17 21 17 13 7 13 7 21"/><polyline points="7 3 7 8 15 8"/></svg>
        Save
      </button>
      <button class="nav-action" onclick="showLoadModal()" style="flex:1;background:linear-gradient(135deg,#7c3aed,#6d28d9);box-shadow:0 2px 12px rgba(109,40,217,.3);" title="Load plan from file">
        <svg viewBox="0 0 24 24"><path d="M21 15v4a2 2 0 0 1-2 2H5a2 2 0 0 1-2-2v-4"/><polyline points="17 8 12 3 7 8"/><line x1="12" y1="3" x2="12" y2="15"/></svg>
        Load
      </button>
    </div>

    <div class="user-pill">
      <div class="user-pill-top">
        <div class="user-avatar" id="user-avatar">?</div>
        <div>
          <strong id="user-name">Loading…</strong>
          <div class="user-pill-sub" id="user-sub">connecting…</div>
        </div>
      </div>
      <div class="status-row">
        <div class="status-dot" id="status-dot"></div>
        <span id="status-text">Connecting…</span>
      </div>
      <button onclick="authLogout()" style="margin-top:8px;width:100%;background:rgba(244,63,94,.08);border:1px solid rgba(244,63,94,.2);color:var(--rose);border-radius:7px;padding:6px 10px;font-size:12px;font-weight:600;font-family:var(--font);cursor:pointer;transition:background .15s;" onmouseover="this.style.background='rgba(244,63,94,.16)'" onmouseout="this.style.background='rgba(244,63,94,.08)'">Sign Out</button>
    </div>
  </div>
</nav>

<div id="main">

  <div id="topbar">
    <h1 id="panel-title">Dashboard</h1>
    <div class="topbar-right">
      <div class="conn-badge">
        <div class="status-dot" id="status-dot2"></div>
        <span id="status-text2" style="font-size:12px">Connecting…</span>
      </div>
      <div class="topbar-date" id="today-str">—</div>
    </div>
  </div>

  <div class="panel active" id="panel-dashboard">

    <div class="stat-grid">
      <div class="stat-card indigo">
        <div class="stat-label">Topics Done</div>
        <div class="stat-value indigo" id="s-done">—</div>
        <div class="stat-sub" id="s-done-sub">of — total</div>
        <div class="stat-icon indigo">
          <svg viewBox="0 0 24 24"><polyline points="20 6 9 17 4 12"/></svg>
        </div>
      </div>
      <div class="stat-card emerald">
        <div class="stat-label">Completion</div>
        <div class="stat-value emerald" id="s-pct">—</div>
        <div class="stat-sub">% of all topics</div>
        <div class="stat-icon emerald">
          <svg viewBox="0 0 24 24"><circle cx="12" cy="12" r="10"/><polyline points="12 6 12 12 16 14"/></svg>
        </div>
      </div>
      <div class="stat-card amber">
        <div class="stat-label">Plan Days</div>
        <div class="stat-value amber" id="s-days">—</div>
        <div class="stat-sub">sessions scheduled</div>
        <div class="stat-icon amber">
          <svg viewBox="0 0 24 24"><rect x="3" y="4" width="18" height="18" rx="2"/><line x1="16" y1="2" x2="16" y2="6"/><line x1="8" y1="2" x2="8" y2="6"/><line x1="3" y1="10" x2="21" y2="10"/></svg>
        </div>
      </div>
      <div class="stat-card violet">
        <div class="stat-label">Hours/Day</div>
        <div class="stat-value violet" id="s-hrs">—</div>
        <div class="stat-sub">daily budget</div>
        <div class="stat-icon violet">
          <svg viewBox="0 0 24 24"><circle cx="12" cy="12" r="10"/><polyline points="12 6 12 12 16 14"/></svg>
        </div>
      </div>
    </div>

    <div class="card">
      <div class="card-hd" style="margin-bottom:10px">
        <span class="card-title">Overall Progress</span>
        <span id="prog-label" style="font-size:12.5px;color:var(--muted2);font-family:var(--mono)">—</span>
      </div>
      <div class="prog-track">
        <div class="prog-fill" id="prog-fill" style="width:0%"></div>
      </div>
    </div>

    <div class="panel-row">
      <div class="card" style="flex:1.2">
        <div class="card-hd">
          <span class="card-title">By Subject</span>
        </div>
        <div id="subject-list"></div>
      </div>

      <div class="card" style="flex:1">
        <div class="card-hd">
          <span class="card-title">Today</span>
          <span class="badge today-badge">Today</span>
        </div>
        <div id="today-session">
          <div class="empty-state" style="padding:20px 0">
            <svg viewBox="0 0 24 24"><circle cx="12" cy="12" r="10"/><line x1="12" y1="8" x2="12" y2="12"/><line x1="12" y1="16" x2="12.01" y2="16"/></svg>
            <p>No session scheduled for today.</p>
          </div>
        </div>
      </div>
    </div>

  </div>

  <div class="panel" id="panel-plan">
    <div class="card" style="padding:14px 20px">
      <div class="filter-bar">
        <input class="search-input" id="plan-search" type="text" placeholder="Search by date or topic name…" oninput="filterPlan(this.value)"/>
        <select class="filter-select" id="plan-status-filter" onchange="filterPlan(document.getElementById('plan-search').value)">
          <option value="all">All Sessions</option>
          <option value="planned">Planned</option>
          <option value="inprog">In Progress</option>
          <option value="completed">Completed</option>
          <option value="missed">Missed</option>
        </select>
      </div>
    </div>
    <div class="session-list" id="session-list">
      <div class="card"><div class="empty-state">
        <svg viewBox="0 0 24 24"><rect x="3" y="4" width="18" height="18" rx="2"/><line x1="16" y1="2" x2="16" y2="6"/><line x1="8" y1="2" x2="8" y2="6"/><line x1="3" y1="10" x2="21" y2="10"/></svg>
        <p>No plan built yet. Click "Rebuild Plan" in the sidebar.</p>
      </div></div>
    </div>
  </div>

  <div class="panel" id="panel-topics">
    <div class="card" style="padding:14px 20px">
      <div class="filter-bar">
        <input class="search-input" id="topic-search" type="text" placeholder="Search topics or subjects…" oninput="renderTopics(allTopics)"/>
        <select class="filter-select" id="topic-filter" onchange="renderTopics(allTopics)">
          <option value="all">All Topics</option>
          <option value="pending">Pending</option>
          <option value="done">Completed</option>
        </select>
        <select class="filter-select" id="diff-filter" onchange="renderTopics(allTopics)">
          <option value="all">All Difficulties</option>
          <option value="1">Easy (1)</option>
          <option value="2">Moderate (2)</option>
          <option value="3">Medium (3)</option>
          <option value="4">Hard (4)</option>
          <option value="5">Very Hard (5)</option>
        </select>
      </div>
    </div>
    <div class="card tbl-wrap" style="padding:0">
      <table>
        <thead>
          <tr>
            <th style="padding-left:20px">Topic</th>
            <th>Subject</th>
            <th>Est. Time</th>
            <th>Difficulty</th>
            <th>Prerequisites</th>
            <th>Status</th>
          </tr>
        </thead>
        <tbody id="topic-tbody"></tbody>
      </table>
      <div id="topics-empty" class="empty-state" style="display:none">
        <svg viewBox="0 0 24 24"><circle cx="11" cy="11" r="8"/><line x1="21" y1="21" x2="16.65" y2="16.65"/></svg>
        <p>No topics match your filters.</p>
      </div>
    </div>
  </div>

  <div class="panel" id="panel-stats">
    <div class="stat-grid">
      <div class="stat-card indigo">
        <div class="stat-label">Topics Completed</div>
        <div class="stat-value indigo" id="stat-done">—</div>
        <div class="stat-sub" id="stat-done-sub">of total</div>
        <div class="stat-icon indigo"><svg viewBox="0 0 24 24"><polyline points="20 6 9 17 4 12"/></svg></div>
      </div>
      <div class="stat-card emerald">
        <div class="stat-label">Sessions Total</div>
        <div class="stat-value emerald" id="stat-sessions">—</div>
        <div class="stat-sub">in plan</div>
        <div class="stat-icon emerald"><svg viewBox="0 0 24 24"><rect x="3" y="4" width="18" height="18" rx="2"/><line x1="3" y1="10" x2="21" y2="10"/></svg></div>
      </div>
      <div class="stat-card amber">
        <div class="stat-label">Pending Topics</div>
        <div class="stat-value amber" id="stat-pending">—</div>
        <div class="stat-sub">remaining</div>
        <div class="stat-icon amber"><svg viewBox="0 0 24 24"><circle cx="12" cy="12" r="10"/><polyline points="12 6 12 12 16 14"/></svg></div>
      </div>
      <div class="stat-card violet">
        <div class="stat-label">Subjects</div>
        <div class="stat-value violet" id="stat-subjects">—</div>
        <div class="stat-sub">enrolled</div>
        <div class="stat-icon violet"><svg viewBox="0 0 24 24"><path d="M4 19.5A2.5 2.5 0 0 1 6.5 17H20"/><path d="M6.5 2H20v20H6.5A2.5 2.5 0 0 1 4 19.5v-15A2.5 2.5 0 0 1 6.5 2z"/></svg></div>
      </div>
    </div>

    <div class="panel-row">
      <div class="card" style="flex:2">
        <div class="card-hd">
          <span class="card-title">Subject Breakdown</span>
        </div>
        <div id="stats-subjects"></div>
      </div>
      <div class="card" style="flex:1">
        <div class="card-hd">
          <span class="card-title">Session Breakdown</span>
        </div>
        <div id="stats-sessions-breakdown" style="display:flex;flex-direction:column;gap:10px"></div>
      </div>
    </div>

    <div class="card">
      <div class="card-hd"><span class="card-title">Hours Distribution</span></div>
      <div id="stats-hours-chart" style="display:flex;align-items:flex-end;gap:6px;height:80px;padding-top:8px"></div>
    </div>
  </div>

  <div class="panel" id="panel-graph">
    <div class="card">
      <div class="card-hd">
        <span class="card-title-main">Prerequisite Dependency Graph</span>
        <button class="btn sm ghost" onclick="loadGraph()">
          <svg viewBox="0 0 24 24"><polyline points="23 4 23 10 17 10"/><path d="M20.49 15a9 9 0 1 1-2.12-9.36L23 10"/></svg>
          Refresh
        </button>
      </div>
      <p style="font-size:13px;color:var(--muted);margin-bottom:16px">Each node is a topic. Arrows point from prerequisite → dependent topic.</p>
      <div id="graph-container" style="position:relative;overflow:auto;height:380px;max-height:380px;background:var(--surface2);border:1px solid var(--border);border-radius:var(--radius);padding:16px">
        <div class="empty-state" id="graph-empty">
          <svg viewBox="0 0 24 24"><circle cx="18" cy="5" r="3"/><circle cx="6" cy="12" r="3"/><circle cx="18" cy="19" r="3"/><line x1="8.59" y1="13.51" x2="15.42" y2="17.49"/><line x1="15.41" y1="6.51" x2="8.59" y2="10.49"/></svg>
          <p>No dependency graph yet. Build a plan first.</p>
        </div>
        <svg id="graph-svg" style="display:none;width:100%;overflow:visible" xmlns="http://www.w3.org/2000/svg"></svg>
      </div>
    </div>
    <div class="card">
      <div class="card-hd"><span class="card-title">Topic Details</span></div>
      <div id="graph-topic-detail" style="color:var(--muted);font-size:13px;max-height:280px;min-height:60px;overflow-y:auto;padding-right:10px;scrollbar-width:thin;scrollbar-color:var(--border2) transparent">Click a node in the graph above to see its prerequisite chain.</div>
    </div>
  </div>

  <div class="panel" id="panel-account">
    <div class="panel-row">
      <div class="card" style="flex:1.1">
        <div class="card-hd"><span class="card-title-main">Account Information</span></div>
        <div id="account-info" style="display:flex;flex-direction:column;gap:10px">
          <div class="empty-state"><p>Loading account info…</p></div>
        </div>
      </div>
      <div class="card" style="flex:0.9">
        <div class="card-hd"><span class="card-title">Current Subjects</span></div>
        <div id="account-subjects" style="display:flex;flex-direction:column;gap:10px">
          <p style="font-size:13px;color:var(--muted)">No subjects loaded.</p>
        </div>
      </div>
    </div>
  </div>

  <div class="panel" id="panel-chat">
    <div class="chat-layout">
      <div class="chat-header">
        <div class="chat-header-left">
          <div class="ai-avatar">🧠</div>
          <div class="chat-header-info">
            <div class="title">Gemini Study Assistant</div>
            <div class="sub">Powered by Google Gemini Flash — context-aware</div>
          </div>
        </div>
        <div class="chat-status">
          <div class="dot" id="chat-dot"></div>
          <span id="chat-status-lbl">Ready</span>
        </div>
      </div>

      <div id="chat-messages">
        <div class="msg-wrap ai">
          <div class="msg-avatar ai-av">✦</div>
          <div class="msg-bubble">👋 Hi! I'm your AI study assistant powered by Gemini. I have full context of your study plan, subjects, and progress.<br/><br/>Ask me anything — study techniques, how to tackle hard topics, or motivation when you need it. I'm here to help you succeed. 🎯</div>
        </div>
      </div>

      <div id="chat-input-area">
        <textarea id="chat-input" rows="2" placeholder="Ask anything about your study plan… (Enter to send, Shift+Enter for newline)"></textarea>
        <button class="chat-send-btn" onclick="sendChat()" id="chat-send-btn">
          <svg viewBox="0 0 24 24"><line x1="22" y1="2" x2="11" y2="13"/><polygon points="22 2 15 22 11 13 2 9 22 2"/></svg>
        </button>
      </div>
    </div>
  </div>

</div><div id="toast">
  <svg class="toast-icon" id="toast-icon" viewBox="0 0 24 24" stroke="currentColor" fill="none" stroke-width="2.5" stroke-linecap="round" stroke-linejoin="round">
    <polyline points="20 6 9 17 4 12"/>
  </svg>
  <span id="toast-msg"></span>
</div>

<!-- ── Load Plan Modal ──────────────────────────────────────────────────── -->
<div class="modal-overlay hidden" id="load-modal">
  <div class="modal-card">
    <div class="modal-title">📂 Load Saved Plan</div>
    <div class="modal-sub">Enter the filename of a previously saved plan. The file must be in the same directory as the app executable.</div>
    <div class="field-label" style="margin-bottom:6px">Plan File</div>
    <input class="setup-input" id="load-filename" type="text" placeholder="study_plan.dat" value="study_plan.dat"/>
    <div class="modal-footer">
      <button class="btn ghost" onclick="hideLoadModal()">Cancel</button>
      <button class="btn" id="load-confirm-btn" onclick="loadPlan()" style="background:var(--indigo)">Load Plan</button>
    </div>
  </div>
</div>

<div class="auth-overlay" id="auth-overlay">
  <div class="auth-card">
    <div class="auth-brand">
      <div class="auth-brand-icon">✦</div>
      <div>
        <div class="auth-brand-title">Study<span style="color:var(--indigo-glow)">Planner</span></div>
        <div class="auth-brand-sub">SMART SCHEDULER v2</div>
      </div>
    </div>

    <div class="auth-tabs">
      <button class="auth-tab active" id="tab-login" onclick="authShowTab('login')">Sign In</button>
      <button class="auth-tab" id="tab-register" onclick="authShowTab('register')">Create Account</button>
    </div>

    <div class="auth-form" id="form-login">
      <div class="auth-field">
        <label for="login-user">Username</label>
        <input class="auth-input" id="login-user" type="text" placeholder="your_username" autocomplete="username"/>
      </div>
      <div class="auth-field">
        <label for="login-pass">Password</label>
        <div class="pw-wrap">
          <input class="auth-input" id="login-pass" type="password" placeholder="••••••••" autocomplete="current-password"/>
          <button type="button" class="pw-toggle" onclick="togglePasswordVisibility('login-pass', this)" aria-label="Show password">
            <svg class="pw-eye" viewBox="0 0 24 24"><path d="M1 12s4-8 11-8 11 8 11 8-4 8-11 8-11-8-11-8z"/><circle cx="12" cy="12" r="3"/></svg>
            <svg class="pw-eye-off" viewBox="0 0 24 24"><path d="M17.94 17.94A10.94 10.94 0 0 1 12 20c-7 0-11-8-11-8a18.45 18.45 0 0 1 5.06-5.94M9.9 4.24A9.12 9.12 0 0 1 12 4c7 0 11 8 11 8a18.5 18.5 0 0 1-2.16 3.19m-6.72-1.07a3 3 0 1 1-4.24-4.24"/><line x1="1" y1="1" x2="23" y2="23"/></svg>
          </button>
        </div>
      </div>
      <div class="auth-err" id="login-err"></div>
      <button class="auth-submit" id="login-btn" onclick="authLogin()">
        Sign In
        <svg viewBox="0 0 24 24" style="width:15px;height:15px;stroke:currentColor;fill:none;stroke-width:2.2"><line x1="5" y1="12" x2="19" y2="12"/><polyline points="12 5 19 12 12 19"/></svg>
      </button>
    </div>

    <div class="auth-form hidden" id="form-register">
      <div class="auth-field">
        <label for="reg-user">Username</label>
        <input class="auth-input" id="reg-user" type="text" placeholder="choose_a_username" autocomplete="username"/>
      </div>
      <div class="auth-field">
        <label for="reg-name">Display Name</label>
        <input class="auth-input" id="reg-name" type="text" placeholder="Your full name"/>
      </div>
      <div class="auth-field">
        <label for="reg-pass">Password</label>
        <div class="pw-wrap">
          <input class="auth-input" id="reg-pass" type="password" placeholder="Min. 8 characters" autocomplete="new-password"/>
          <button type="button" class="pw-toggle" onclick="togglePasswordVisibility('reg-pass', this)" aria-label="Show password">
            <svg class="pw-eye" viewBox="0 0 24 24"><path d="M1 12s4-8 11-8 11 8 11 8-4 8-11 8-11-8-11-8z"/><circle cx="12" cy="12" r="3"/></svg>
            <svg class="pw-eye-off" viewBox="0 0 24 24"><path d="M17.94 17.94A10.94 10.94 0 0 1 12 20c-7 0-11-8-11-8a18.45 18.45 0 0 1 5.06-5.94M9.9 4.24A9.12 9.12 0 0 1 12 4c7 0 11 8 11 8a18.5 18.5 0 0 1-2.16 3.19m-6.72-1.07a3 3 0 1 1-4.24-4.24"/><line x1="1" y1="1" x2="23" y2="23"/></svg>
          </button>
        </div>
      </div>
      <div class="auth-field">
        <label for="reg-hours">Daily Study Hours</label>
        <div class="num-wrap">
          <input class="auth-input" id="reg-hours" type="number" min="0.5" max="16" step="0.5" value="6" placeholder="e.g. 6"/>
          <div class="num-controls">
            <button type="button" class="num-ctrl" onclick="this.parentNode.previousElementSibling.stepUp()"><svg viewBox="0 0 24 24"><polyline points="18 15 12 9 6 15"/></svg></button>
            <button type="button" class="num-ctrl" onclick="this.parentNode.previousElementSibling.stepDown()"><svg viewBox="0 0 24 24"><polyline points="6 9 12 15 18 9"/></svg></button>
          </div>
        </div>
      </div>
      <div class="auth-err" id="reg-err"></div>
      <button class="auth-submit" id="reg-btn" onclick="authRegister()">
        Create Account
        <svg viewBox="0 0 24 24" style="width:15px;height:15px;stroke:currentColor;fill:none;stroke-width:2.2"><line x1="5" y1="12" x2="19" y2="12"/><polyline points="12 5 19 12 12 19"/></svg>
      </button>
    </div>
  </div>
</div>

<div class="setup-overlay hidden" id="setup-overlay">
  <div class="setup-modal">
    <div class="setup-header">
      <div class="setup-logo">
        <div class="setup-logo-icon">✦</div>
        <div>
          <div class="setup-title">Study<span style="color:var(--indigo-glow)">Planner</span> Setup</div>
          <div class="setup-sub">Let's build your personalised study schedule</div>
        </div>
      </div>
    </div>

    <div class="setup-step-indicator">
      <div class="step-dot active" id="si-0">1</div>
      <div class="step-line" id="sl-0"></div>
      <div class="step-dot" id="si-1">2</div>
      <div class="step-line" id="sl-1"></div>
      <div class="step-dot" id="si-2">3</div>
    </div>

    <div class="setup-body">
      <div class="setup-step active" id="setup-step-0">
        <div>
          <div class="field-label">Daily Study Budget</div>
          <div class="field-desc">How many hours can you study each day?</div>
          <div class="num-wrap">
            <input class="setup-input" id="sw-hours" type="number" min="0.5" max="16" step="0.5" value="6" placeholder="e.g. 6"/>
            <div class="num-controls">
              <button type="button" class="num-ctrl" onclick="this.parentNode.previousElementSibling.stepUp()"><svg viewBox="0 0 24 24"><polyline points="18 15 12 9 6 15"/></svg></button>
              <button type="button" class="num-ctrl" onclick="this.parentNode.previousElementSibling.stepDown()"><svg viewBox="0 0 24 24"><polyline points="6 9 12 15 18 9"/></svg></button>
            </div>
          </div>
        </div>
        <div class="setup-error" id="sw-err-0"></div>
        <div style="margin-top:20px;padding-top:18px;border-top:1px solid var(--border);text-align:center">
          <div style="font-size:12px;color:var(--muted);margin-bottom:8px">Already have a saved plan for this account?</div>
          <button type="button" class="btn ghost" id="setup-load-btn" onclick="loadPlanFromSetup()">
            Load Existing Plan
          </button>
        </div>
      </div>

      <div class="setup-step" id="setup-step-1">
        <div style="display:flex;justify-content:space-between;align-items:center">
          <div>
            <div class="field-label">Subjects &amp; Topics</div>
            <div style="font-size:12.5px;color:var(--muted)">Add each subject with its exam date and study topics.</div>
          </div>
        </div>
        <div id="sw-subjects" style="display:flex;flex-direction:column;gap:14px"></div>
        <button class="add-subj-btn" onclick="swAddSubject()">
          <svg viewBox="0 0 24 24"><line x1="12" y1="5" x2="12" y2="19"/><line x1="5" y1="12" x2="19" y2="12"/></svg>
          Add Subject
        </button>
        <div class="setup-error" id="sw-err-1"></div>
      </div>

      <div class="setup-step" id="setup-step-2">
        <div>
          <div class="field-label">Review Your Plan</div>
          <div style="font-size:12.5px;color:var(--muted)">Check everything looks right before we generate your schedule.</div>
        </div>
        <div class="review-section" id="sw-review"></div>
        <div class="setup-error" id="sw-err-2"></div>
      </div>
    </div>

    <div class="setup-footer">
      <button class="btn ghost" id="sw-back-btn" onclick="swBack()" style="display:none">Back</button>
      <button class="btn" id="sw-next-btn" onclick="swNext()" style="background:var(--indigo)">
        Next
        <svg viewBox="0 0 24 24" style="width:14px;height:14px;stroke:currentColor;fill:none;stroke-width:2.2"><polyline points="9 18 15 12 9 6"/></svg>
      </button>
    </div>

  </div>
</div>

<script>
// ═══════════════════════════════════════════════════════════════════════════
// Configuration & state
// ═══════════════════════════════════════════════════════════════════════════
const API = 'http://localhost:8765';
let allSessions = [];
let allTopics   = [];
let userInitial = '?';
const PANELS = ['dashboard','plan','topics','stats','graph','account','chat'];
const PANEL_TITLES = {
  dashboard: 'Dashboard',
  plan:      'Study Plan',
  topics:    'Topics',
  stats:     'Statistics',
  graph:     'Dependency Graph',
  account:   'Account',
  chat:      'AI Assistant'
};

// ═══════════════════════════════════════════════════════════════════════════
// Constellation canvas — signature ambient effect
// ═══════════════════════════════════════════════════════════════════════════
(function initConstellation() {
  const canvas = document.getElementById('constellation');
  const ctx = canvas.getContext('2d');
  let W, H, stars = [], mx = 0, my = 0;

  function resize() {
    W = canvas.width  = canvas.offsetWidth;
    H = canvas.height = canvas.offsetHeight;
  }

  function makeStar() {
    return {
      x: Math.random() * W,
      y: Math.random() * H,
      r: Math.random() * 1.2 + .3,
      vx: (Math.random() - .5) * .12,
      vy: (Math.random() - .5) * .12,
      a: Math.random()
    };
  }

  function init() {
    resize();
    stars = Array.from({length: 55}, makeStar);
  }

  function draw() {
    ctx.clearRect(0, 0, W, H);
    // Draw connections
    for (let i = 0; i < stars.length; i++) {
      for (let j = i + 1; j < stars.length; j++) {
        const dx = stars[i].x - stars[j].x;
        const dy = stars[i].y - stars[j].y;
        const d  = Math.sqrt(dx*dx + dy*dy);
        if (d < 70) {
          ctx.beginPath();
          ctx.moveTo(stars[i].x, stars[i].y);
          ctx.lineTo(stars[j].x, stars[j].y);
          ctx.strokeStyle = `rgba(99,102,241,${(1 - d/70) * .35})`;
          ctx.lineWidth = .7;
          ctx.stroke();
        }
      }
    }
    // Draw stars
    for (const s of stars) {
      ctx.beginPath();
      ctx.arc(s.x, s.y, s.r, 0, Math.PI*2);
      ctx.fillStyle = `rgba(129,140,248,${.4 + s.a * .6})`;
      ctx.fill();
    }
  }

  function tick() {
    for (const s of stars) {
      s.x += s.vx + (mx - W/2) * .00004;
      s.y += s.vy + (my - H/2) * .00004;
      if (s.x < 0) s.x = W;
      if (s.x > W) s.x = 0;
      if (s.y < 0) s.y = H;
      if (s.y > H) s.y = 0;
    }
    draw();
    requestAnimationFrame(tick);
  }

  document.getElementById('sidebar').addEventListener('mousemove', e => {
    const r = canvas.getBoundingClientRect();
    mx = e.clientX - r.left;
    my = e.clientY - r.top;
  });

  window.addEventListener('resize', () => { resize(); });
  init();
  tick();
})();

// ═══════════════════════════════════════════════════════════════════════════
// Navigation
// ═══════════════════════════════════════════════════════════════════════════
function switchPanel(name) {
  PANELS.forEach(p => {
    document.getElementById('panel-'+p).classList.toggle('active', p===name);
    document.getElementById('nav-'+p).classList.toggle('active', p===name);
  });
  document.getElementById('panel-title').textContent = PANEL_TITLES[name];
  if (name === 'plan')    renderPlan(allSessions);
  if (name === 'topics')  renderTopics(allTopics);
  if (name === 'stats')   renderStats();
  if (name === 'graph')   loadGraph();
  if (name === 'account') loadAccount();
}

// ═══════════════════════════════════════════════════════════════════════════
// Date / today
// ═══════════════════════════════════════════════════════════════════════════
const todayStr = new Date().toISOString().slice(0,10);
document.getElementById('today-str').textContent = new Date().toLocaleDateString('en-US',{
  weekday:'short', year:'numeric', month:'short', day:'numeric'
});

// ═══════════════════════════════════════════════════════════════════════════
// Status polling
// ═══════════════════════════════════════════════════════════════════════════
async function checkStatus() {
  try {
    const r = await fetch(API+'/api/status', {signal: AbortSignal.timeout(3000)});
    const d = await r.json();
    if (!d.loggedIn) {
      // Session expired or logged out — show auth screen
      authShowOverlay(true);
      ['status-dot','status-dot2'].forEach(id => document.getElementById(id).className = 'status-dot');
      ['status-text','status-text2'].forEach(id => document.getElementById(id).textContent = 'Not logged in');
      return false;
    }
    ['status-dot','status-dot2'].forEach(id =>
      document.getElementById(id).className = 'status-dot ok'
    );
    ['status-text','status-text2'].forEach(id =>
      document.getElementById(id).textContent = 'Connected'
    );
    const name = d.displayName || d.username || '—';
    document.getElementById('user-name').textContent = name;
    document.getElementById('user-sub').textContent  = '@' + d.username + ' · ' + d.preferredDailyHours + 'h/day';
    userInitial = name.charAt(0).toUpperCase();
    document.getElementById('user-avatar').textContent = userInitial;
    document.getElementById('s-hrs').textContent = parseFloat(d.preferredDailyHours).toFixed(1);
    return true;
  } catch {
    ['status-dot','status-dot2'].forEach(id =>
      document.getElementById(id).className = 'status-dot'
    );
    ['status-text','status-text2'].forEach(id =>
      document.getElementById(id).textContent = 'Backend offline'
    );
    document.getElementById('user-name').textContent = 'Offline';
    document.getElementById('user-sub').textContent  = 'Start the C++ app first';
    return false;
  }
}

// ═══════════════════════════════════════════════════════════════════════════
// Data loading
// ═══════════════════════════════════════════════════════════════════════════
async function loadAll() {
  const status = await checkStatus();
  if (!status) return; // not logged in, auth overlay already shown
  try {
    const [planRes, topicsRes] = await Promise.all([
      fetch(API+'/api/plan'),
      fetch(API+'/api/topics')
    ]);
    const plan   = await planRes.json();
    const topics = await topicsRes.json();
    allSessions = plan.sessions   || [];
    allTopics   = topics.topics   || [];

    // Triage for empty plan to invoke Setup Wizard
    if (allTopics.length === 0) {
      const setupOverlay = document.getElementById('setup-overlay');
      // Only invoke step 0 if the overlay isn't already active (prevents reverting progress)
      if (setupOverlay.classList.contains('hidden')) {
        setupOverlay.classList.remove('hidden');
        swShowStep(0);
      }
    } else {
      document.getElementById('setup-overlay').classList.add('hidden');
    }

    renderDashboard(plan, topics);
    const active = PANELS.find(p => document.getElementById('panel-'+p).classList.contains('active'));
    if (active === 'plan')   renderPlan(allSessions);
    if (active === 'topics') renderTopics(allTopics);
    if (active === 'stats')  renderStats();
  } catch(e) {
    console.error('loadAll error', e);
  }
}

// ═══════════════════════════════════════════════════════════════════════════
// Dashboard
// ═══════════════════════════════════════════════════════════════════════════
function renderDashboard(plan, topics) {
  const ts    = topics.topics || [];
  const done  = ts.filter(t => t.completed).length;
  const total = ts.length;
  const pct   = total ? Math.round(100 * done / total) : 0;

  document.getElementById('s-done').textContent     = done;
  document.getElementById('s-done-sub').textContent = 'of ' + total + ' total';
  document.getElementById('s-pct').textContent      = pct + '%';
  document.getElementById('s-days').textContent     = plan.totalDays || '—';
  document.getElementById('prog-fill').style.width  = pct + '%';
  document.getElementById('prog-label').textContent = done + ' / ' + total + ' topics';

  // Color the bar based on completion
  const fill = document.getElementById('prog-fill');
  fill.className = 'prog-fill' + (pct >= 100 ? ' emerald' : pct < 30 ? ' amber' : '');

  // Subject breakdown
  const bySubject = {};
  ts.forEach(t => {
    if (!bySubject[t.subject]) bySubject[t.subject] = {done:0, total:0};
    bySubject[t.subject].total++;
    if (t.completed) bySubject[t.subject].done++;
  });

  const sl = document.getElementById('subject-list');
  const subjects = Object.entries(bySubject);
  if (!subjects.length) {
    sl.innerHTML = '<p style="font-size:13px;color:var(--muted)">No subjects loaded.</p>';
  } else {
    sl.innerHTML = subjects.map(([name, v]) => {
      const p = v.total ? Math.round(100 * v.done / v.total) : 0;
      const cls = p === 100 ? 'emerald' : p > 50 ? '' : 'amber';
      return `<div class="subject-row">
        <div class="subject-meta">
          <span class="subject-name">${name}</span>
          <span class="subject-count">${v.done}/${v.total}</span>
        </div>
        <div class="prog-track"><div class="prog-fill ${cls}" style="width:${p}%"></div></div>
      </div>`;
    }).join('');
  }

  // Today's session
  const todaySess = allSessions.find(s => s.date === todayStr);
  const tsDiv = document.getElementById('today-session');
  if (!todaySess) {
    tsDiv.innerHTML = `<div class="empty-state" style="padding:16px 0">
      <svg viewBox="0 0 24 24" width="28" height="28" stroke="var(--muted)" fill="none" stroke-width="1.5"><circle cx="12" cy="12" r="10"/><line x1="12" y1="8" x2="12" y2="12"/><line x1="12" y1="16" x2="12.01" y2="16"/></svg>
      <p style="font-size:12.5px">No session scheduled for today.</p>
    </div>`;
  } else {
    const chips = (todaySess.topics||[]).map(t =>
      `<span class="chip ${t.completed ? 'done' : ''}">${t.name}</span>`
    ).join('');
    tsDiv.innerHTML = `<div class="today-card">
      <div class="today-header">
        <div>
          <div class="today-title">Session #${todaySess.id}</div>
          <div class="today-hours">${todaySess.plannedHours}h planned</div>
        </div>
        <span class="badge ${todaySess.statusClass}">${todaySess.status}</span>
      </div>
      <div class="chips">${chips || '<span style="color:var(--muted);font-size:12.5px">No topics assigned.</span>'}</div>
    </div>`;
  }
}

// ═══════════════════════════════════════════════════════════════════════════
// Study Plan
// ═══════════════════════════════════════════════════════════════════════════
function renderPlan(sessions) {
  const q       = (document.getElementById('plan-search')?.value || '').toLowerCase();
  const statusF = document.getElementById('plan-status-filter')?.value || 'all';

  const filtered = sessions.filter(s => {
    const textMatch   = !q || s.date.includes(q) || (s.topics||[]).some(t => t.name.toLowerCase().includes(q));
    const statusMatch = statusF === 'all' || s.statusClass === statusF;
    return textMatch && statusMatch;
  });

  const el = document.getElementById('session-list');
  if (!filtered.length) {
    el.innerHTML = `<div class="card"><div class="empty-state">
      <svg viewBox="0 0 24 24" width="32" height="32" stroke="var(--muted)" fill="none" stroke-width="1.5"><rect x="3" y="4" width="18" height="18" rx="2"/><line x1="16" y1="2" x2="16" y2="6"/><line x1="8" y1="2" x2="8" y2="6"/><line x1="3" y1="10" x2="21" y2="10"/></svg>
      <p>${sessions.length ? 'No sessions match your filters.' : 'No plan built yet. Click "Rebuild Plan" in the sidebar.'}</p>
    </div></div>`;
    return;
  }

  el.innerHTML = filtered.map(s => {
    const isToday = s.date === todayStr;
    const cls = isToday ? 'is-today' : s.statusClass === 'missed' ? 'is-missed' :
                s.statusClass === 'completed' ? 'is-completed' :
                s.statusClass === 'inprog' ? 'is-inprog' : '';
    const chips = (s.topics||[]).map(t => {
      const doneAttrs = t.completed
        ? ` onclick="undoTopic(${t.id})" style="cursor:pointer" title="Click to undo"`
        : '';
      return `<span class="chip ${t.completed ? 'done' : ''}"${doneAttrs}>${t.name} <span style="opacity:.6;font-size:10.5px">${parseFloat(t.hours).toFixed(1)}h</span></span>`;
    }).join('');
    const todayLabel = isToday ? `<span class="badge today-badge" style="font-size:10px">TODAY</span>` : '';

    let actions = '';
    const btnStyle = 'style="padding:6px 12px;font-size:12px"';
    if (s.statusClass === 'planned') {
      actions = `<button class="btn ghost" ${btnStyle} onclick="sessionAction('start', ${s.id})">Start Session</button>
                 <button class="btn ghost" ${btnStyle} onclick="sessionAction('missed', ${s.id})">Mark Missed</button>`;
    } else if (s.statusClass === 'inprog') {
      actions = `<button class="btn" ${btnStyle} style="background:var(--emerald,#10b981)" onclick="sessionComplete(${s.id})">Complete Session</button>
                 <button class="btn ghost" ${btnStyle} onclick="sessionAction('undo', ${s.id})">Undo Start</button>`;
    } else if (s.statusClass === 'completed' || s.statusClass === 'missed') {
      actions = `<button class="btn ghost" ${btnStyle} onclick="sessionAction('undo', ${s.id})">Undo</button>`;
    }

    return `<div class="sess-card ${cls}">
      <div class="sess-top">
        <div>
          <div class="sess-date-row">
            <span class="sess-num">#${s.id}</span>
            <span class="sess-date">${s.date}</span>
            ${todayLabel}
          </div>
          <div class="sess-hours" style="margin-top:3px">${parseFloat(s.plannedHours).toFixed(1)}h planned</div>
        </div>
        <span class="badge ${s.statusClass}">${s.status}</span>
      </div>
      <div class="chips">${chips}</div>
      <div class="sess-actions" style="display:flex;gap:8px;margin-top:12px;flex-wrap:wrap">${actions}</div>
    </div>`;
  }).join('');
}

function filterPlan(q) { renderPlan(allSessions); }

// ═══════════════════════════════════════════════════════════════════════════
// Topics
// ═══════════════════════════════════════════════════════════════════════════
const DIFF_LABEL = ['','Easy','Moderate','Medium','Hard','Very Hard'];
const DIFF_CLS   = ['','diff-1','diff-2','diff-3','diff-4','diff-5'];

function renderTopics(topics) {
  const q     = (document.getElementById('topic-search')?.value || '').toLowerCase();
  const statusF = document.getElementById('topic-filter')?.value || 'all';
  const diffF   = document.getElementById('diff-filter')?.value  || 'all';

  const shown = topics.filter(t => {
    const textOk   = !q || t.name.toLowerCase().includes(q) || t.subject.toLowerCase().includes(q);
    const statusOk = statusF === 'all' || (statusF === 'done' && t.completed) || (statusF === 'pending' && !t.completed);
    const diffOk   = diffF === 'all' || String(t.difficulty) === diffF;
    return textOk && statusOk && diffOk;
  });

  const tbody = document.getElementById('topic-tbody');
  const empty = document.getElementById('topics-empty');

  if (!shown.length) {
    tbody.innerHTML = '';
    empty.style.display = 'flex';
    return;
  }
  empty.style.display = 'none';

  tbody.innerHTML = shown.map(t => {
    const dCls  = DIFF_CLS[t.difficulty] || '';
    const dLbl  = DIFF_LABEL[t.difficulty] || t.difficulty;
    const pips  = [1,2,3,4,5].map(i =>
      `<span class="diff-pip ${dCls} ${i <= t.difficulty ? 'lit' : ''}"></span>`
    ).join('');
    const btnCls = t.completed ? 'mark-btn done' : 'mark-btn';
    const btnTxt = t.completed
      ? `<svg viewBox="0 0 24 24"><polyline points="20 6 9 17 4 12"/></svg> Done`
      : `Mark Done`;

    // Prerequisites cell
    const prereqs = t.prereqs || [];
    let prereqCell = '';
    if (prereqs.length === 0) {
      prereqCell = `<span style="font-size:11.5px;color:var(--muted)">None</span>`;
    } else {
      prereqCell = prereqs.map(p => {
        const cls = p.completed ? 'chip done' : 'chip';
        return `<span class="${cls}" title="${p.completed ? 'Completed' : 'Pending'}">${p.name}</span>`;
      }).join(' ');
    }

    return `<tr class="${t.completed ? 'done-row' : ''}">
      <td class="topic-name-cell" style="padding-left:20px">
        <strong>${t.name}</strong>
      </td>
      <td style="color:var(--muted2)">${t.subject}</td>
      <td><span class="hours-tag">${parseFloat(t.estimatedHours).toFixed(1)}h</span></td>
      <td>
        <div class="diff-bar ${dCls}">
          ${pips}
          <span style="font-size:11.5px;margin-left:5px;color:currentColor">${dLbl}</span>
        </div>
      </td>
      <td><div class="chips" style="gap:4px">${prereqCell}</div></td>
      <td>
        <button class="${btnCls}" onclick="${t.completed ? `undoTopic(${t.id})` : `markDone(${t.id})`}" title="${t.completed ? 'Click to undo' : 'Mark this topic done'}">
          ${btnTxt}
        </button>
      </td>
    </tr>`;
  }).join('');
}

async function markDone(topicId) {
  try {
    const r = await fetch(API+'/api/mark-done', {
      method: 'POST',
      headers: {'Content-Type':'application/json'},
      body: JSON.stringify({topicId})
    });
    const d = await r.json();
    if (d.ok) {
      toast(d.message || 'Topic marked as done!', 'ok');
      await loadAll();
    } else {
      toast('Could not mark done: ' + d.message, 'err');
    }
  } catch(e) {
    toast('Backend connection error', 'err');
  }
}

// ═══════════════════════════════════════════════════════════════════════════
// Statistics
// ═══════════════════════════════════════════════════════════════════════════
function renderStats() {
  const ts         = allTopics;
  const done       = ts.filter(t => t.completed).length;
  const total      = ts.length;
  const pending    = total - done;
  const bySubject  = {};
  const subjectSet = new Set();

  ts.forEach(t => {
    subjectSet.add(t.subject);
    if (!bySubject[t.subject]) bySubject[t.subject] = {done:0, total:0, hours:0};
    bySubject[t.subject].total++;
    if (t.completed) bySubject[t.subject].done++;
    bySubject[t.subject].hours += parseFloat(t.estimatedHours)||0;
  });

  document.getElementById('stat-done').textContent      = done;
  document.getElementById('stat-done-sub').textContent  = 'of ' + total + ' total';
  document.getElementById('stat-sessions').textContent  = allSessions.length;
  document.getElementById('stat-pending').textContent   = pending;
  document.getElementById('stat-subjects').textContent  = subjectSet.size;

  // Subject breakdown
  const ssEl = document.getElementById('stats-subjects');
  ssEl.innerHTML = Object.entries(bySubject).map(([name, v]) => {
    const p = v.total ? Math.round(100 * v.done / v.total) : 0;
    const cls = p === 100 ? 'emerald' : p > 50 ? '' : 'amber';
    return `<div class="subject-row">
      <div class="subject-meta">
        <span class="subject-name">${name}</span>
        <span class="subject-count" style="display:flex;gap:8px;align-items:center">
          <span>${v.done}/${v.total} topics</span>
          <span style="color:var(--muted)">·</span>
          <span>${v.hours.toFixed(1)}h estimated</span>
        </span>
      </div>
      <div class="prog-track"><div class="prog-fill ${cls}" style="width:${p}%"></div></div>
    </div>`;
  }).join('');

  // Session breakdown
  const planned   = allSessions.filter(s => s.statusClass === 'planned').length;
  const inprog    = allSessions.filter(s => s.statusClass === 'inprog').length;
  const completed = allSessions.filter(s => s.statusClass === 'completed').length;
  const missed    = allSessions.filter(s => s.statusClass === 'missed').length;
  const sessBreak = document.getElementById('stats-sessions-breakdown');
  const sessItems = [
    {label:'Planned',    count: planned,   cls: 'planned'},
    {label:'In Progress',count: inprog,    cls: 'inprog'},
    {label:'Completed',  count: completed, cls: 'completed'},
    {label:'Missed',     count: missed,    cls: 'missed'},
  ];
  sessBreak.innerHTML = sessItems.map(si => `
    <div style="display:flex;justify-content:space-between;align-items:center">
      <span class="badge ${si.cls}">${si.label}</span>
      <span style="font-size:14px;font-weight:600;font-family:var(--mono);color:var(--text-dim)">${si.count}</span>
    </div>`
  ).join('');

  // Hours chart (bar chart of hours per subject)
  const maxH = Math.max(1, ...Object.values(bySubject).map(v => v.hours));
  const chartEl = document.getElementById('stats-hours-chart');
  const colors  = ['var(--indigo-glow)','var(--emerald)','var(--amber)','var(--violet)','var(--cyan)','var(--rose)'];
  chartEl.innerHTML = Object.entries(bySubject).map(([name, v], i) => {
    const h = Math.round((v.hours / maxH) * 76);
    return `<div style="flex:1;display:flex;flex-direction:column;align-items:center;gap:5px">
      <div style="font-size:11px;color:var(--muted2);font-family:var(--mono)">${v.hours.toFixed(0)}h</div>
      <div style="width:100%;height:${h}px;background:${colors[i%colors.length]};border-radius:4px 4px 0 0;opacity:.8;transition:height .4s;min-height:4px"></div>
      <div style="font-size:10px;color:var(--muted);text-align:center;max-width:60px;overflow:hidden;white-space:nowrap;text-overflow:ellipsis">${name}</div>
    </div>`;
  }).join('');
}

// ═══════════════════════════════════════════════════════════════════════════
// Rebuild plan
// ═══════════════════════════════════════════════════════════════════════════
async function buildPlan() {
  toast('Rebuilding plan…', '');
  try {
    const r = await fetch(API+'/api/build-plan', {method:'POST'});
    const d = await r.json();
    if (d.ok) {
      toast(d.message || 'Plan rebuilt!', 'ok');
      await loadAll();
    } else {
      toast('Error: ' + d.message, 'err');
    }
  } catch(e) {
    toast('Backend connection error', 'err');
  }
}

// ═══════════════════════════════════════════════════════════════════════════
// AI Chat
// ═══════════════════════════════════════════════════════════════════════════
const chatBox = document.getElementById('chat-messages');
const chatInp = document.getElementById('chat-input');
let chatBusy  = false;

chatInp.addEventListener('keydown', e => {
  if (e.key === 'Enter' && !e.shiftKey) {
    e.preventDefault();
    sendChat();
  }
});

// Auto-resize textarea
chatInp.addEventListener('input', () => {
  chatInp.style.height = 'auto';
  chatInp.style.height = Math.min(chatInp.scrollHeight, 140) + 'px';
});

function appendMsg(role, html, isHtml) {
  const wrap = document.createElement('div');
  wrap.className = 'msg-wrap ' + role;
  const av = document.createElement('div');
  av.className = 'msg-avatar ' + (role === 'ai' ? 'ai-av' : 'user-av');
  av.textContent = role === 'ai' ? '✦' : userInitial;
  const bub = document.createElement('div');
  bub.className = 'msg-bubble';
  if (isHtml) bub.innerHTML = html;
  else        bub.textContent = html;
  wrap.appendChild(av);
  wrap.appendChild(bub);
  chatBox.appendChild(wrap);
  chatBox.scrollTop = chatBox.scrollHeight;
  return bub;
}

async function sendChat() {
  if (chatBusy) return;
  const msg = chatInp.value.trim();
  if (!msg) return;
  chatInp.value = '';
  chatInp.style.height = 'auto';
  appendMsg('user', msg);

  chatBusy = true;
  const dot = document.getElementById('chat-dot');
  const lbl = document.getElementById('chat-status-lbl');
  dot.className = 'dot thinking';
  lbl.textContent = 'Thinking…';

  // Typing indicator
  const typingBub = appendMsg('ai', '<div class="typing-dots"><span></span><span></span><span></span></div>', true);

  try {
    const r = await fetch(API+'/api/chat', {
      method: 'POST',
      headers: {'Content-Type':'application/json'},
      body: JSON.stringify({message: msg})
    });
    const d = await r.json();
    typingBub.parentElement.remove();
    if (d.reply) {
      appendMsg('ai', d.reply);
    } else {
      appendMsg('ai', '⚠ ' + (d.message || 'No response from AI.'));
    }
  } catch(e) {
    typingBub.parentElement.remove();
    appendMsg('ai', '⚠ Could not reach the backend. Make sure the C++ app is running on port 8765.');
  }

  dot.className = 'dot';
  lbl.textContent = 'Ready';
  chatBusy = false;
}

// ═══════════════════════════════════════════════════════════════════════════
// Toast notifications
// ═══════════════════════════════════════════════════════════════════════════
let toastTimer = null;
function toast(msg, type) {
  const el   = document.getElementById('toast');
  const icon = document.getElementById('toast-icon');
  const msgEl= document.getElementById('toast-msg');

  msgEl.textContent = msg;
  el.className = 'show ' + (type||'');

  if (type === 'err') {
    icon.innerHTML = '<circle cx="12" cy="12" r="10"/><line x1="15" y1="9" x2="9" y2="15"/><line x1="9" y1="9" x2="15" y2="15"/>';
  } else if (type === 'ok') {
    icon.innerHTML = '<polyline points="20 6 9 17 4 12"/>';
  } else {
    icon.innerHTML = '<div class="spin" style="width:15px;height:15px"></div>';
    icon.style.stroke = 'none';
  }

  clearTimeout(toastTimer);
  toastTimer = setTimeout(() => { el.className = ''; }, 3400);
}

// ═══════════════════════════════════════════════════════════════════════════
// Setup Wizard
// ═══════════════════════════════════════════════════════════════════════════
let swStep = 0;
const SW_STEPS = 3;
let swSubjectCounter = 0;

function swShowStep(n) {
  for (let i = 0; i < SW_STEPS; i++) {
    const s = document.getElementById('setup-step-' + i);
    if (s) s.classList.toggle('active', i === n);
    const d = document.getElementById('si-' + i);
    if (d) {
      d.classList.toggle('active', i === n);
      d.classList.toggle('done', i < n);
    }
    if (i < SW_STEPS - 1) {
      const l = document.getElementById('sl-' + i);
      if (l) l.classList.toggle('done', i < n);
    }
  }
  document.getElementById('sw-back-btn').style.display = n > 0 ? '' : 'none';
  const nextBtn = document.getElementById('sw-next-btn');
  nextBtn.innerHTML = n === SW_STEPS - 1
    ? 'Build Plan <svg viewBox="0 0 24 24" style="width:14px;height:14px;stroke:currentColor;fill:none;stroke-width:2.2"><polyline points="23 4 23 10 17 10"/><path d="M20.49 15a9 9 0 1 1-2.12-9.36L23 10"/></svg>'
    : 'Next <svg viewBox="0 0 24 24" style="width:14px;height:14px;stroke:currentColor;fill:none;stroke-width:2.2"><polyline points="9 18 15 12 9 6"/></svg>';
  swStep = n;
}

function swErr(step, msg) {
  const el = document.getElementById('sw-err-' + step);
  if (!el) return;
  el.textContent = msg;
  el.classList.toggle('show', !!msg);
}

function swBack() { if (swStep > 0) swShowStep(swStep - 1); }

function swNext() {
  swErr(swStep, '');
  if (swStep === 0) {
    const h = parseFloat(document.getElementById('sw-hours').value);
    if (isNaN(h) || h < 0.5 || h > 16) { swErr(0, 'Please enter a valid number of hours between 0.5 and 16.'); return; }
    if (document.getElementById('sw-subjects').children.length === 0) swAddSubject();
    swShowStep(1);
  } else if (swStep === 1) {
    const err = swValidateSubjects();
    if (err) { swErr(1, err); return; }
    swBuildReview();
    swShowStep(2);
  } else if (swStep === 2) {
    swSubmit();
  }
}

function swAddSubject() {
  const id = ++swSubjectCounter;
  const div = document.createElement('div');
  div.className = 'subj-card';
  div.id = 'sw-subj-' + id;
  div.innerHTML = `
    <div class="subj-card-header">
      <span class="subj-card-title">Subject ${id}</span>
      <button class="remove-subj-btn" onclick="swRemoveSubject(${id})" title="Remove subject">
        <svg viewBox="0 0 24 24"><polyline points="3 6 5 6 21 6"/><path d="M19 6l-1 14a2 2 0 0 1-2 2H8a2 2 0 0 1-2-2L5 6"/><path d="M10 11v6"/><path d="M14 11v6"/><path d="M9 6V4h6v2"/></svg>
      </button>
    </div>
    <div class="setup-row">
      <div>
        <div class="field-label">Subject Name</div>
        <input class="setup-input" id="sw-sname-${id}" type="text" placeholder="e.g. Mathematics"/>
      </div>
      <div>
        <div class="field-label">Exam Date</div>
        <input class="setup-input" id="sw-sexam-${id}" type="date"/>
      </div>
    </div>
    <div>
      <div class="field-label" style="margin-bottom:8px">Topics</div>
      <div class="topic-row topic-row-header" style="margin-bottom:4px;padding:0 2px">
        <span>Topic Name</span><span>Hours</span><span>Difficulty</span><span>Prerequisites</span><span></span>
      </div>
      <div id="sw-topics-${id}" style="display:flex;flex-direction:column;gap:6px"></div>
      <button class="add-topic-btn" onclick="swAddTopic(${id})" style="margin-top:8px">+ Add Topic</button>
    </div>`;
  document.getElementById('sw-subjects').appendChild(div);
  // Set min date to tomorrow
  const tomorrow = new Date(); tomorrow.setDate(tomorrow.getDate() + 1);
  document.getElementById('sw-sexam-' + id).min = tomorrow.toISOString().slice(0, 10);
  swAddTopic(id);
}

function swRemoveSubject(id) {
  const el = document.getElementById('sw-subj-' + id);
  if (el) el.remove();
}

let swTopicCounter = 0;

// ── Prereq dropdown helpers ────────────────────────────────────────────────
// Close all open prereq panels when clicking outside
document.addEventListener('click', function(e) {
  if (!e.target.closest('.prereq-dropdown-wrap')) {
    document.querySelectorAll('.prereq-panel.open').forEach(p => p.classList.remove('open'));
  }
});

function togglePrereqPanel(tid) {
  const panel = document.getElementById('sw-preqpanel-' + tid);
  const wasOpen = panel.classList.contains('open');
  // Close all panels first
  document.querySelectorAll('.prereq-panel.open').forEach(p => p.classList.remove('open'));
  if (!wasOpen) {
    refreshPrereqPanel(tid);
    panel.classList.add('open');
  }
}

// Rebuild the option list for a given topic's prereq dropdown.
// Shows all OTHER topics that currently have a non-empty name, across all subjects.
function refreshPrereqPanel(tid) {
  const panel   = document.getElementById('sw-preqpanel-' + tid);
  const empty   = document.getElementById('sw-preqempty-' + tid);
  if (!panel) return;

  // Collect all topic tids with names, excluding this topic itself
  const allTopics = [];
  document.querySelectorAll('.topic-row[data-subj-id]').forEach(tr => {
    const otid = parseInt(tr.id.replace('sw-trow-', ''));
    if (otid === tid) return;
    const nameEl = document.getElementById('sw-tname-' + otid);
    const name = nameEl ? nameEl.value.trim() : '';
    if (name) allTopics.push({ tid: otid, name });
  });

  // Remove existing option elements (keep the empty notice)
  panel.querySelectorAll('.prereq-option').forEach(el => el.remove());

  if (!allTopics.length) {
    empty.style.display = '';
    return;
  }
  empty.style.display = 'none';

  // Get currently selected set (stored as JSON on the wrap element)
  const wrap = document.getElementById('sw-preqwrap-' + tid);
  let selected = wrap._prereqSelected || new Set();
  wrap._prereqSelected = selected;

  for (const t of allTopics) {
    const opt = document.createElement('label');
    opt.className = 'prereq-option';
    const chk = document.createElement('input');
    chk.type = 'checkbox';
    chk.value = t.name;
    chk.checked = selected.has(t.name);
    chk.addEventListener('change', () => {
      if (chk.checked) selected.add(t.name);
      else selected.delete(t.name);
      updatePrereqButton(tid);
    });
    opt.appendChild(chk);
    opt.appendChild(document.createTextNode(t.name));
    panel.appendChild(opt);
  }
}

function updatePrereqButton(tid) {
  const wrap = document.getElementById('sw-preqwrap-' + tid);
  const btn  = document.getElementById('sw-preqbtn-'  + tid);
  if (!wrap || !btn) return;
  const sel = wrap._prereqSelected ? [...wrap._prereqSelected] : [];
  btn.textContent = sel.length ? sel.join(', ') : 'None selected';
}

function getPrereqNames(tid) {
  const wrap = document.getElementById('sw-preqwrap-' + tid);
  return wrap && wrap._prereqSelected ? [...wrap._prereqSelected] : [];
}

function swAddTopic(subjId) {
  const tid = ++swTopicCounter;
  const row = document.createElement('div');
  row.className = 'topic-row';
  row.id = 'sw-trow-' + tid;
  row.innerHTML = `
    <input class="setup-input" id="sw-tname-${tid}" type="text" placeholder="Topic name" style="font-size:13px;padding:8px 12px"/>
    <div class="num-wrap">
      <input class="setup-input" id="sw-thrs-${tid}" type="number" min="0.5" max="20" step="0.5" value="2" style="font-size:13px;padding:8px 10px"/>
      <div class="num-controls">
        <button type="button" class="num-ctrl" onclick="this.parentNode.previousElementSibling.stepUp()"><svg viewBox="0 0 24 24"><polyline points="18 15 12 9 6 15"/></svg></button>
        <button type="button" class="num-ctrl" onclick="this.parentNode.previousElementSibling.stepDown()"><svg viewBox="0 0 24 24"><polyline points="6 9 12 15 18 9"/></svg></button>
      </div>
    </div>
    <select class="setup-input filter-select" id="sw-tdiff-${tid}" style="font-size:13px;padding:8px 10px">
      <option value="1">1 – Easy</option>
      <option value="2">2 – Moderate</option>
      <option value="3" selected>3 – Medium</option>
      <option value="4">4 – Hard</option>
      <option value="5">5 – Very Hard</option>
    </select>
    <div class="prereq-dropdown-wrap" id="sw-preqwrap-${tid}">
      <button type="button" class="prereq-trigger" id="sw-preqbtn-${tid}" onclick="togglePrereqPanel(${tid})">None selected</button>
      <div class="prereq-panel" id="sw-preqpanel-${tid}">
        <div class="prereq-empty" id="sw-preqempty-${tid}">Add more topics first</div>
      </div>
    </div>
    <button class="del-row-btn" onclick="swRemoveTopic(${tid})" title="Remove">
      <svg viewBox="0 0 24 24"><line x1="18" y1="6" x2="6" y2="18"/><line x1="6" y1="6" x2="18" y2="18"/></svg>
    </button>`;
  document.getElementById('sw-topics-' + subjId).appendChild(row);
  row.dataset.subjId = subjId;
  // Init the selected-set for this topic
  document.getElementById('sw-preqwrap-' + tid)._prereqSelected = new Set();
}

function swRemoveTopic(tid) {
  const el = document.getElementById('sw-trow-' + tid);
  if (el) el.remove();
  // Clean up any stale selections referencing this topic's name in other dropdowns
  // (nothing to do structurally — they'll simply not find the checkbox on next open)
}

function swValidateSubjects() {
  const cards = document.getElementById('sw-subjects').querySelectorAll('.subj-card');
  if (!cards.length) return 'Add at least one subject.';
  const today = new Date(); today.setHours(0,0,0,0);
  for (const card of cards) {
    const sid = card.id.replace('sw-subj-', '');
    const name = (document.getElementById('sw-sname-' + sid)?.value || '').trim();
    const exam = document.getElementById('sw-sexam-' + sid)?.value;
    if (!name) return 'All subjects must have a name.';
    if (!exam) return `"${name}" is missing an exam date.`;
    if (new Date(exam + 'T00:00:00') <= today) return `Exam date for "${name}" must be in the future.`;
    const topicRows = card.querySelectorAll('.topic-row[data-subj-id]');
    if (!topicRows.length) return `"${name}" must have at least one topic.`;
    for (const tr of topicRows) {
      const tid = tr.id.replace('sw-trow-', '');
      const tname = (document.getElementById('sw-tname-' + tid)?.value || '').trim();
      if (!tname) return `A topic in "${name}" has no name.`;
    }
  }

  // ── Cycle detection across ALL topics (DFS-based topological sort) ────────
  // Build a name→prereqNames adjacency map from every topic currently defined.
  const adjMap = {};   // topicName → Set of prerequisite names
  document.querySelectorAll('.topic-row[data-subj-id]').forEach(tr => {
    const tid  = parseInt(tr.id.replace('sw-trow-', ''));
    const name = (document.getElementById('sw-tname-' + tid)?.value || '').trim();
    if (!name) return;
    adjMap[name] = new Set(getPrereqNames(tid).filter(p => p !== name));
  });

  // DFS colouring: 0 = unvisited, 1 = in current path, 2 = done
  const colour = {};
  for (const n of Object.keys(adjMap)) colour[n] = 0;

  // Returns the cycle path as an array if one is found, otherwise null.
  function dfs(node, path) {
    colour[node] = 1;
    path.push(node);
    for (const prereq of (adjMap[node] || [])) {
      if (!(prereq in colour)) continue;        // prereq not in map → skip
      if (colour[prereq] === 1) {
        // Found a cycle — extract the loop portion
        const loopStart = path.indexOf(prereq);
        return [...path.slice(loopStart), prereq];
      }
      if (colour[prereq] === 0) {
        const result = dfs(prereq, path);
        if (result) return result;
      }
    }
    path.pop();
    colour[node] = 2;
    return null;
  }

  for (const node of Object.keys(adjMap)) {
    if (colour[node] === 0) {
      const cycle = dfs(node, []);
      if (cycle) {
        return `Circular dependency detected: ${cycle.join(' → ')}. A topic cannot be its own prerequisite (directly or through a chain).`;
      }
    }
  }
  // ── End cycle detection ───────────────────────────────────────────────────

  return '';
}

function swBuildReview() {
  const hours = parseFloat(document.getElementById('sw-hours').value);
  const cards = document.getElementById('sw-subjects').querySelectorAll('.subj-card');
  let html = `<div style="background:var(--surface2);border:1px solid var(--border);border-radius:var(--radius);padding:12px 16px;margin-bottom:4px">
    <div style="font-size:12px;color:var(--muted2);font-weight:600;text-transform:uppercase;letter-spacing:.7px">Daily Budget</div>
    <div style="font-size:20px;font-weight:700;color:var(--violet);font-family:var(--mono);margin-top:4px">${hours}h / day</div>
  </div>`;
  for (const card of cards) {
    const sid = card.id.replace('sw-subj-', '');
    const name = document.getElementById('sw-sname-' + sid)?.value.trim();
    const exam = document.getElementById('sw-sexam-' + sid)?.value;
    const topicRows = card.querySelectorAll('.topic-row[data-subj-id]');
    let topicsHtml = '';
    for (const tr of topicRows) {
      const tid = parseInt(tr.id.replace('sw-trow-', ''));
      const tn = document.getElementById('sw-tname-' + tid)?.value.trim();
      const th = document.getElementById('sw-thrs-' + tid)?.value;
      const td = document.getElementById('sw-tdiff-' + tid)?.value;
      const prereqs = getPrereqNames(tid);
      const DLBL = ['','Easy','Moderate','Medium','Hard','Very Hard'];
      const prereqLabel = prereqs.length ? ` &nbsp;·&nbsp; <span style="color:var(--violet)">needs: ${prereqs.join(', ')}</span>` : '';
      topicsHtml += `<div class="review-topic"><span class="review-topic-name">${tn}</span><span style="font-family:var(--mono);font-size:11.5px;color:var(--muted)">${th}h &nbsp;·&nbsp; Diff ${td} ${DLBL[td]||''}${prereqLabel}</span></div>`;
    }
    html += `<div class="review-subj">
      <div class="review-subj-title"><span>${name}</span><span class="review-subj-exam">Exam: ${exam}</span></div>
      ${topicsHtml}
    </div>`;
  }
  document.getElementById('sw-review').innerHTML = html;
}

async function swSubmit() {
  const nextBtn = document.getElementById('sw-next-btn');
  nextBtn.disabled = true;
  nextBtn.innerHTML = '<div class="spin"></div> Building…';
  swErr(2, '');

  const hours = parseFloat(document.getElementById('sw-hours').value);
  const cards = document.getElementById('sw-subjects').querySelectorAll('.subj-card');
  const subjects = [];
  for (const card of cards) {
    const sid = card.id.replace('sw-subj-', '');
    const name = document.getElementById('sw-sname-' + sid)?.value.trim();
    const exam = document.getElementById('sw-sexam-' + sid)?.value;
    const topicRows = card.querySelectorAll('.topic-row[data-subj-id]');
    const topics = [];
    for (const tr of topicRows) {
      const tid = parseInt(tr.id.replace('sw-trow-', ''));
      topics.push({
        name:           document.getElementById('sw-tname-' + tid)?.value.trim(),
        estimatedHours: parseFloat(document.getElementById('sw-thrs-' + tid)?.value) || 2,
        difficulty:     parseInt(document.getElementById('sw-tdiff-' + tid)?.value) || 3,
        prerequisites:  getPrereqNames(tid)
      });
    }
    subjects.push({ name, examDate: exam, topics });
  }

  try {
    const r = await fetch(API + '/api/setup', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({ dailyHours: hours, subjects })
    });
    const d = await r.json();
    if (d.ok) {
      document.getElementById('setup-overlay').classList.add('hidden');
      toast('Study plan built! ' + (d.message || ''), 'ok');
      await loadAll();
    } else {
      swErr(2, d.message || 'Setup failed. Please try again.');
      nextBtn.disabled = false;
      nextBtn.innerHTML = 'Build Plan <svg viewBox="0 0 24 24" style="width:14px;height:14px;stroke:currentColor;fill:none;stroke-width:2.2"><polyline points="23 4 23 10 17 10"/><path d="M20.49 15a9 9 0 1 1-2.12-9.36L23 10"/></svg>';
    }
  } catch(e) {
    swErr(2, 'Could not reach the backend. Make sure the C++ app is running on port 8765.');
    nextBtn.disabled = false;
    nextBtn.innerHTML = 'Build Plan <svg viewBox="0 0 24 24" style="width:14px;height:14px;stroke:currentColor;fill:none;stroke-width:2.2"><polyline points="23 4 23 10 17 10"/><path d="M20.49 15a9 9 0 1 1-2.12-9.36L23 10"/></svg>';
  }
}

// ═══════════════════════════════════════════════════════════════════════════
// Auth UI helpers
// ═══════════════════════════════════════════════════════════════════════════
function togglePasswordVisibility(inputId, btn) {
  const input = document.getElementById(inputId);
  if (!input) return;
  const showing = input.type === 'password';
  input.type = showing ? 'text' : 'password';
  btn.classList.toggle('showing', showing);
  btn.setAttribute('aria-label', showing ? 'Hide password' : 'Show password');
}

function authShowTab(tab) {
  document.getElementById('tab-login').classList.toggle('active', tab === 'login');
  document.getElementById('tab-register').classList.toggle('active', tab === 'register');
  document.getElementById('form-login').classList.toggle('hidden', tab !== 'login');
  document.getElementById('form-register').classList.toggle('hidden', tab !== 'register');
  document.getElementById('login-err').classList.remove('show');
  document.getElementById('reg-err').classList.remove('show');
}

function authShowOverlay(show) {
  document.getElementById('auth-overlay').classList.toggle('hidden', !show);
}

async function authLogin() {
  const btn  = document.getElementById('login-btn');
  const errEl= document.getElementById('login-err');
  const user = document.getElementById('login-user').value.trim();
  const pass = document.getElementById('login-pass').value;
  errEl.classList.remove('show');
  if (!user || !pass) { errEl.textContent = 'Username and password are required.'; errEl.classList.add('show'); return; }
  btn.disabled = true;
  btn.innerHTML = '<div class="spin"></div> Signing in…';
  try {
    const r = await fetch(API + '/api/login', {
      method: 'POST',
      headers: {'Content-Type': 'application/json'},
      body: JSON.stringify({username: user, password: pass})
    });
    const d = await r.json();
    if (d.ok) {
      authShowOverlay(false);
      document.getElementById('login-pass').value = '';
      await loadAll();
    } else {
      errEl.textContent = d.message || 'Invalid credentials.';
      errEl.classList.add('show');
    }
  } catch(e) {
    errEl.textContent = 'Could not reach server. Is the app running?';
    errEl.classList.add('show');
  }
  btn.disabled = false;
  btn.innerHTML = 'Sign In <svg viewBox="0 0 24 24" style="width:15px;height:15px;stroke:currentColor;fill:none;stroke-width:2.2"><line x1="5" y1="12" x2="19" y2="12"/><polyline points="12 5 19 12 12 19"/></svg>';
}

async function authRegister() {
  const btn    = document.getElementById('reg-btn');
  const errEl  = document.getElementById('reg-err');
  const user   = document.getElementById('reg-user').value.trim();
  const name   = document.getElementById('reg-name').value.trim();
  const pass   = document.getElementById('reg-pass').value;
  const hours  = parseFloat(document.getElementById('reg-hours').value) || 6;
  errEl.classList.remove('show');
  if (!user || !pass) { errEl.textContent = 'Username and password are required.'; errEl.classList.add('show'); return; }
  if (pass.length < 8) { errEl.textContent = 'Password must be at least 8 characters.'; errEl.classList.add('show'); return; }
  btn.disabled = true;
  btn.innerHTML = '<div class="spin"></div> Creating account…';
  try {
    const r = await fetch(API + '/api/register', {
      method: 'POST',
      headers: {'Content-Type': 'application/json'},
      body: JSON.stringify({username: user, password: pass, displayName: name || user, dailyHours: hours})
    });
    const d = await r.json();
    if (d.ok) {
      authShowOverlay(false);
      document.getElementById('reg-pass').value = '';
      await loadAll();
    } else {
      errEl.textContent = d.message || 'Registration failed.';
      errEl.classList.add('show');
    }
  } catch(e) {
    errEl.textContent = 'Could not reach server. Is the app running?';
    errEl.classList.add('show');
  }
  btn.disabled = false;
  btn.innerHTML = 'Create Account <svg viewBox="0 0 24 24" style="width:15px;height:15px;stroke:currentColor;fill:none;stroke-width:2.2"><line x1="5" y1="12" x2="19" y2="12"/><polyline points="12 5 19 12 12 19"/></svg>';
}

async function authLogout() {
  try {
    await fetch(API + '/api/logout', {method: 'POST'});
  } catch(e) {}
  authShowOverlay(true);
  authShowTab('login');
  // Reset UI state
  allSessions = [];
  allTopics   = [];
  document.getElementById('user-name').textContent = 'Loading…';
  document.getElementById('user-sub').textContent  = 'connecting…';
  document.getElementById('user-avatar').textContent = '?';
  document.getElementById('setup-overlay').classList.add('hidden');
}

// ═══════════════════════════════════════════════════════════════════════════
// Save / Load Plan
// ═══════════════════════════════════════════════════════════════════════════
async function savePlan() {
  try {
    const r = await fetch(API + '/api/save-plan', { method: 'POST' });
    const d = await r.json();
    if (d.ok) {
      toast('Plan saved ✓', 'ok');
    } else {
      toast(d.message || 'Save failed.', 'err');
    }
  } catch(e) {
    toast('Could not reach backend.', 'err');
  }
}

function showLoadModal() {
  document.getElementById('load-modal').classList.remove('hidden');
}

function hideLoadModal() {
  document.getElementById('load-modal').classList.add('hidden');
}

async function loadPlan() {
  const btn = document.getElementById('load-confirm-btn');
  btn.disabled = true;
  btn.innerHTML = '<div class="spin"></div> Loading…';
  try {
    const r = await fetch(API + '/api/load-plan', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({})
    });
    const d = await r.json();
    if (d.ok) {
      hideLoadModal();
      toast(d.message || 'Plan loaded ✓', 'ok');
      await loadAll();
    } else {
      toast(d.message || 'Load failed.', 'err');
    }
  } catch(e) {
    toast('Could not reach backend.', 'err');
  }
  btn.disabled = false;
  btn.innerHTML = 'Load Plan';
}

// Called from the setup screen's "Load Existing Plan" link — lets a user
// who already has a saved plan skip the subject/topic wizard entirely.
async function loadPlanFromSetup() {
  const btn = document.getElementById('setup-load-btn');
  btn.disabled = true;
  const original = btn.textContent;
  btn.textContent = 'Loading…';
  try {
    const r = await fetch(API + '/api/load-plan', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({})
    });
    const d = await r.json();
    if (d.ok) {
      document.getElementById('setup-overlay').classList.add('hidden');
      toast(d.message || 'Plan loaded ✓', 'ok');
      await loadAll();
    } else {
      toast(d.message || 'No saved plan found for this account.', 'err');
    }
  } catch(e) {
    toast('Could not reach backend.', 'err');
  }
  btn.disabled = false;
  btn.textContent = original;
}

// ═══════════════════════════════════════════════════════════════════════════
// Session controls (start / complete / mark missed / undo) & topic undo
// ═══════════════════════════════════════════════════════════════════════════
async function sessionAction(kind, sessionId) {
  const endpoints = { start: '/api/session-start', missed: '/api/session-missed', undo: '/api/session-undo' };
  try {
    const r = await fetch(API + endpoints[kind], {
      method: 'POST',
      headers: {'Content-Type':'application/json'},
      body: JSON.stringify({sessionId})
    });
    const d = await r.json();
    if (d.ok) { toast(d.message || 'Updated.', 'ok'); await loadAll(); }
    else toast(d.message || 'Action failed.', 'err');
  } catch(e) {
    toast('Backend connection error', 'err');
  }
}

async function sessionComplete(sessionId) {
  const hours = prompt('Actual hours spent on this session?', '');
  if (hours === null) return;
  const focus = prompt('Focus score (0-100)?', '80');
  if (focus === null) return;
  try {
    const r = await fetch(API + '/api/session-complete', {
      method: 'POST',
      headers: {'Content-Type':'application/json'},
      body: JSON.stringify({
        sessionId,
        actualHours: parseFloat(hours) || 0,
        focusScore: Math.max(0, Math.min(100, parseInt(focus) || 80))
      })
    });
    const d = await r.json();
    if (d.ok) { toast(d.message || 'Session completed.', 'ok'); await loadAll(); }
    else toast(d.message || 'Could not complete session.', 'err');
  } catch(e) {
    toast('Backend connection error', 'err');
  }
}

async function undoTopic(topicId) {
  try {
    const r = await fetch(API + '/api/undo-topic', {
      method: 'POST',
      headers: {'Content-Type':'application/json'},
      body: JSON.stringify({topicId})
    });
    const d = await r.json();
    if (d.ok) { toast(d.message || 'Topic undone.', 'ok'); await loadAll(); }
    else toast(d.message || 'Could not undo.', 'err');
  } catch(e) {
    toast('Backend connection error', 'err');
  }
}


document.getElementById('login-pass').addEventListener('keydown', e => { if (e.key === 'Enter') authLogin(); });
document.getElementById('login-user').addEventListener('keydown', e => { if (e.key === 'Enter') authLogin(); });
document.getElementById('reg-pass').addEventListener('keydown',  e => { if (e.key === 'Enter') authRegister(); });

// ═══════════════════════════════════════════════════════════════════════════
// Dependency Graph
// ═══════════════════════════════════════════════════════════════════════════
let graphData = null;

async function loadGraph() {
  try {
    const r = await fetch(API + '/api/graph');
    const d = await r.json();
    graphData = d;
    renderGraph(d);
  } catch(e) {
    document.getElementById('graph-empty').style.display = 'flex';
    document.getElementById('graph-svg').style.display   = 'none';
  }
}

function renderGraph(data) {
  const nodes = data.nodes || [];
  const edges = data.edges || [];
  const empty = document.getElementById('graph-empty');
  const svg   = document.getElementById('graph-svg');

  if (!nodes.length) {
    empty.style.display = 'flex';
    svg.style.display   = 'none';
    return;
  }
  empty.style.display = 'none';
  svg.style.display   = 'block';

  // ── Layout constants ──────────────────────────────────────────────────────
  // Larger circles so text never overflows
  const R    = 46;   // circle radius (was 36)
  const colW = 130;  // horizontal distance between circle CENTERS
  const rowH = 115;  // vertical distance between circle CENTERS
  const padX = R + 10;
  const padY = R + 20;

  // ── Group nodes by subject ────────────────────────────────────────────────
  const subjects = [...new Set(nodes.map(n => n.subject))];
  const subjectCols = {};
  subjects.forEach((s, si) => {
    const subNodes = nodes.filter(n => n.subject === s);
    subjectCols[s] = subNodes.map((n, ni) => ({
      ...n,
      x: padX + si * colW,
      y: padY + ni * rowH
    }));
  });

  const posMap = {};
  Object.values(subjectCols).flat().forEach(n => { posMap[n.id] = n; });

  const totalW = subjects.length * colW + padX;
  const maxRows = Math.max(...Object.values(subjectCols).map(c => c.length));
  const totalH = maxRows * rowH + padY + R;
  svg.setAttribute('viewBox', `0 0 ${totalW} ${totalH}`);
  svg.setAttribute('height', totalH);

  const DIFF_COLORS = ['','#10b981','#22d3ee','#f59e0b','#f43f5e','#ff3d6e'];

  // ── Helper: wrap text into lines that fit inside the circle ──────────────
  // Max pixel width inside circle at given y-offset from center:  2*sqrt(R²-dy²)
  // We approximate: at dy=0 usable width ≈ 2*(R-6)px.
  // At font-size 10px, ~1 char ≈ 6px → max ~13 chars per line.
  function wrapName(name) {
    const MAX_CHARS = 13;
    const words = name.split(' ');
    const lines = [];
    let cur = '';
    for (const w of words) {
      const test = cur ? cur + ' ' + w : w;
      if (test.length <= MAX_CHARS) {
        cur = test;
      } else {
        if (cur) lines.push(cur);
        // If single word too long, hard-truncate
        cur = w.length > MAX_CHARS ? w.slice(0, MAX_CHARS - 1) + '…' : w;
      }
    }
    if (cur) lines.push(cur);
    // Limit to 2 lines max; if there's still overflow, truncate last line
    if (lines.length > 2) {
      const joined = lines.slice(1).join(' ');
      lines.splice(1);
      lines.push(joined.length > MAX_CHARS ? joined.slice(0, MAX_CHARS - 1) + '…' : joined);
    }
    return lines; // ['line1'] or ['line1', 'line2']
  }

  let html = `<defs>
    <marker id="arrow" markerWidth="10" markerHeight="7" refX="9" refY="3.5" orient="auto">
      <polygon points="0 0, 10 3.5, 0 7" fill="#6366f1" opacity="0.7"/>
    </marker>
  </defs>`;

  // ── Subject column labels ─────────────────────────────────────────────────
  subjects.forEach((s, si) => {
    const cx = padX + si * colW;
    const label = s.length > 18 ? s.slice(0, 17) + '…' : s;
    html += `<text x="${cx}" y="${padY - R - 6}" text-anchor="middle" font-size="11" fill="#64748b" font-family="Inter,sans-serif" font-weight="600" letter-spacing="0.5">${label}</text>`;
  });

  // ── Edges ─────────────────────────────────────────────────────────────────
  edges.forEach(e => {
    const from = posMap[e.from];
    const to   = posMap[e.to];
    if (!from || !to) return;
    const dx = to.x - from.x, dy = to.y - from.y;
    const len = Math.sqrt(dx*dx + dy*dy) || 1;
    const nx = dx/len, ny = dy/len;
    const x1 = from.x + nx*R, y1 = from.y + ny*R;
    const x2 = to.x   - nx*R, y2 = to.y   - ny*R;
    html += `<line x1="${x1.toFixed(1)}" y1="${y1.toFixed(1)}" x2="${x2.toFixed(1)}" y2="${y2.toFixed(1)}"
      stroke="#6366f1" stroke-width="1.8" stroke-opacity="0.55" marker-end="url(#arrow)"/>`;
  });

  // ── Nodes ─────────────────────────────────────────────────────────────────
  Object.values(subjectCols).flat().forEach(n => {
    const col    = DIFF_COLORS[n.difficulty] || '#6366f1';
    const fill   = n.completed ? 'rgba(16,185,129,0.15)' : 'rgba(17,24,39,0.95)';
    const stroke = n.completed ? '#10b981' : col;
    const clipId = 'clip-n' + n.id;
    const lines  = wrapName(n.name);           // 1 or 2 name lines
    const twoLines = lines.length === 2;

    // Vertical layout inside circle (all positions relative to circle center n.y)
    // Total text block height:  name(s) + meta + optional done badge
    // We centre the block vertically inside the circle.
    const lineH    = 13;   // px between text baselines
    const metaSize = 9;
    const nameSize = 10;

    // Calculate starting y so block is vertically centred
    const nameLines  = twoLines ? 2 : 1;
    const hasDone    = n.completed;
    const totalItems = nameLines + 1 + (hasDone ? 1 : 0);  // name lines + meta + done
    const blockH     = totalItems * lineH;
    let   curY       = n.y - blockH / 2 + lineH * 0.75;    // baseline of first item

    const nameY1 = curY;                           curY += lineH;
    const nameY2 = twoLines ? curY : null;         if (twoLines) curY += lineH;
    const metaY  = curY;                           curY += lineH;
    const doneY  = hasDone ? curY : null;

    html += `
    <defs><clipPath id="${clipId}"><circle cx="${n.x}" cy="${n.y}" r="${R - 2}"/></clipPath></defs>
    <g class="graph-node" onclick="showGraphTopicDetail(${n.id})" style="cursor:pointer">
      <circle cx="${n.x}" cy="${n.y}" r="${R}" fill="${fill}" stroke="${stroke}" stroke-width="2.5"/>
      <g clip-path="url(#${clipId})">
        <text x="${n.x}" y="${nameY1.toFixed(1)}" text-anchor="middle"
          font-size="${nameSize}" font-weight="700" fill="#e2e8f0"
          font-family="Inter,sans-serif">${lines[0]}</text>
        ${twoLines ? `<text x="${n.x}" y="${nameY2.toFixed(1)}" text-anchor="middle"
          font-size="${nameSize}" font-weight="700" fill="#e2e8f0"
          font-family="Inter,sans-serif">${lines[1]}</text>` : ''}
        <text x="${n.x}" y="${metaY.toFixed(1)}" text-anchor="middle"
          font-size="${metaSize}" fill="#94a3b8"
          font-family="JetBrains Mono,monospace">${parseFloat(n.hours).toFixed(1)}h · D${n.difficulty}</text>
        ${hasDone ? `<text x="${n.x}" y="${doneY.toFixed(1)}" text-anchor="middle"
          font-size="8" fill="#10b981" font-family="Inter,sans-serif">✓ done</text>` : ''}
      </g>
      ${n.prereqCount > 0 ? `
        <circle cx="${n.x + R - 8}" cy="${n.y - R + 8}" r="10" fill="#6366f1"/>
        <text x="${n.x + R - 8}" y="${(n.y - R + 12).toFixed(1)}" text-anchor="middle"
          font-size="9" fill="#fff" font-family="Inter,sans-serif" font-weight="700">${n.prereqCount}</text>` : ''}
    </g>`;
  });

  svg.innerHTML = html;
}

function showGraphTopicDetail(topicId) {
  const topic = (graphData?.nodes || []).find(n => n.id === topicId);
  if (!topic) return;
  const prereqNodes = (graphData?.edges || [])
    .filter(e => e.to === topicId)
    .map(e => (graphData?.nodes || []).find(n => n.id === e.from))
    .filter(Boolean);
  const unlocksNodes = (graphData?.edges || [])
    .filter(e => e.from === topicId)
    .map(e => (graphData?.nodes || []).find(n => n.id === e.to))
    .filter(Boolean);

  const prereqHtml = prereqNodes.length
    ? prereqNodes.map(p => `<span class="chip ${p.completed ? 'done' : ''}">${p.name}</span>`).join(' ')
    : `<span style="color:var(--muted);font-size:12.5px">None — can be studied immediately</span>`;
  const unlocksHtml = unlocksNodes.length
    ? unlocksNodes.map(u => `<span class="chip">${u.name}</span>`).join(' ')
    : `<span style="color:var(--muted);font-size:12.5px">No dependents</span>`;

  document.getElementById('graph-topic-detail').innerHTML = `
    <div style="display:flex;flex-direction:column;gap:12px">
      <div>
        <div style="font-size:16px;font-weight:600;color:var(--text);margin-bottom:4px">${topic.name}</div>
        <div style="font-size:12px;color:var(--muted2);font-family:var(--mono)">${topic.subject} · ${parseFloat(topic.hours).toFixed(1)}h · Difficulty ${topic.difficulty} · ${topic.completed ? '<span style="color:var(--emerald)">Completed</span>' : 'Pending'}</div>
      </div>
      <div>
        <div style="font-size:11px;font-weight:600;color:var(--muted2);text-transform:uppercase;letter-spacing:.7px;margin-bottom:6px">Prerequisites (must finish first)</div>
        <div class="chips">${prereqHtml}</div>
      </div>
      <div>
        <div style="font-size:11px;font-weight:600;color:var(--muted2);text-transform:uppercase;letter-spacing:.7px;margin-bottom:6px">Unlocks (becomes available after this)</div>
        <div class="chips">${unlocksHtml}</div>
      </div>
    </div>`;
}

// ═══════════════════════════════════════════════════════════════════════════
// Account
// ═══════════════════════════════════════════════════════════════════════════
async function loadAccount() {
  try {
    const r = await fetch(API + '/api/account');
    const d = await r.json();
    if (!d.ok) { return; }
    renderAccount(d);
  } catch(e) {}
}

function renderAccount(d) {
  const infoEl = document.getElementById('account-info');
  const rows = [
    ['Username',         d.username],
    ['Display Name',     d.displayName],
    ['Account Created',  d.createdAt],
    ['Last Login',       d.lastLogin],
    ['Total Logins',     d.loginCount],
    ['Topics Completed', d.topicsDone + ' / ' + d.topicsTotal],
    ['Sessions Done',    d.sessionsDone],
    ['Active Daily Hrs', parseFloat(d.activeDailyHours).toFixed(1) + ' h  (current plan)'],
    ['Saved Hrs Pref',   parseFloat(d.savedDailyHours).toFixed(1) + ' h  (stored in CSV)'],
  ];
  infoEl.innerHTML = rows.map(([label, val]) => `
    <div style="display:flex;justify-content:space-between;align-items:center;padding:9px 0;border-bottom:1px solid var(--border)">
      <span style="font-size:12.5px;color:var(--muted2);font-weight:500">${label}</span>
      <span style="font-size:13.5px;color:var(--text);font-family:var(--mono);font-weight:600">${val}</span>
    </div>`).join('');

  // Subjects
  const subjEl = document.getElementById('account-subjects');
  const subjects = d.subjects || [];
  if (!subjects.length) {
    subjEl.innerHTML = '<p style="font-size:13px;color:var(--muted)">No subjects in current plan.</p>';
    return;
  }
  subjEl.innerHTML = subjects.map(s => {
    const pct = s.topicsTotal ? Math.round(100 * s.topicsDone / s.topicsTotal) : 0;
    const cls = pct === 100 ? 'emerald' : pct > 50 ? '' : 'amber';
    return `<div class="subject-row">
      <div class="subject-meta">
        <span class="subject-name">${s.name}</span>
        <span class="subject-count" style="display:flex;flex-direction:column;align-items:flex-end;gap:2px">
          <span>${s.topicsDone}/${s.topicsTotal} topics</span>
          <span style="font-size:10.5px;color:var(--muted);font-family:var(--mono)">Exam: ${s.examDate}</span>
        </span>
      </div>
      <div class="prog-track"><div class="prog-fill ${cls}" style="width:${pct}%"></div></div>
    </div>`;
  }).join('');
}


async function init() {
  try {
    const r = await fetch(API + '/api/status', {signal: AbortSignal.timeout(4000)});
    const d = await r.json();
    if (d.loggedIn) {
      authShowOverlay(false);
      await loadAll();
    } else {
      authShowOverlay(true);
    }
  } catch(e) {
    // Server not yet ready — show auth overlay so user can wait & try
    authShowOverlay(true);
    document.getElementById('login-err').textContent = 'Waiting for server… please try again in a moment.';
    document.getElementById('login-err').classList.add('show');
  }
}

init();
setInterval(checkStatus, 12000);
setInterval(loadAll,     30000);
</script>
</body>
</html>
)RAW";

// ── Constructor / Destructor ──────────────────────────────────────────────────

HttpServer::HttpServer(Student*& studentRef, PlannerEngine*& engineRef,
                       StudyChatbot& chatbot, AuthManager& auth, ActiveSession& session)
    : student(studentRef), engine(engineRef),
      chatbot(chatbot), auth(auth), session(session) {}

HttpServer::~HttpServer() { stop(); }

// ── Route registration ─────────────────────────────────────────────────────────

void HttpServer::registerRoutes() {
    auto* srv = static_cast<httplib::Server*>(serverPtr);

    // CORS pre-flight for every route
    srv->Options(".*", [](const httplib::Request&, httplib::Response& res) {
        res.set_header("Access-Control-Allow-Origin",  "*");
        res.set_header("Access-Control-Allow-Methods", "GET, POST, OPTIONS");
        res.set_header("Access-Control-Allow-Headers", "Content-Type");
        res.status = 200;
    });

    auto withCors = [](httplib::Response& res) {
        res.set_header("Access-Control-Allow-Origin", "*");
    };

    // ── GET / — serve the GUI ───────────────────────────────────────────────
    srv->Get("/", [&](const httplib::Request&, httplib::Response& res) {
        withCors(res);
        res.set_content(GUI_HTML, "text/html");
    });

    // ── POST /api/login  body: {"username":"...","password":"..."} ────────────
    srv->Post("/api/login", [&](const httplib::Request& req, httplib::Response& res) {
        withCors(res);
        string username = parseJsonField(req.body, "username");
        string password = parseJsonField(req.body, "password");
        if (username.empty() || password.empty()) {
            res.set_content("{\"ok\":false,\"message\":\"Username and password are required.\"}", "application/json");
            return;
        }
        // If someone is already logged in, log them out first
        if (session.isLoggedIn) {
            auth.logout(session);
            if (student) { delete student; student = nullptr; }
            if (engine)  { delete engine;  engine  = nullptr; }
        }
        AuthResult ar = auth.loginUser(username, password, session);
        if (ar == AuthResult::Success) {
            res.set_content(
                "{\"ok\":true,\"displayName\":" + jsonStr(session.displayName)
                + ",\"preferredDailyHours\":" + to_string(session.preferredDailyHours) + "}",
                "application/json");
        } else {
            res.set_content(
                "{\"ok\":false,\"message\":" + jsonStr(describeAuthResult(ar)) + "}",
                "application/json");
        }
    });

    // ── POST /api/register  body: {"username":"...","password":"...","displayName":"...","dailyHours":6} ──
    srv->Post("/api/register", [&](const httplib::Request& req, httplib::Response& res) {
        withCors(res);
        string username    = parseJsonField(req.body, "username");
        string password    = parseJsonField(req.body, "password");
        string displayName = parseJsonField(req.body, "displayName");
        string dhStr       = parseJsonField(req.body, "dailyHours");
        float  dailyHours  = dhStr.empty() ? 6.0f : stof(dhStr);
        if (username.empty() || password.empty()) {
            res.set_content("{\"ok\":false,\"message\":\"Username and password are required.\"}", "application/json");
            return;
        }
        if (displayName.empty()) displayName = username;
        AuthResult ar = auth.registerUser(username, password, displayName, dailyHours);
        if (ar == AuthResult::Success) {
            // Auto-login after successful registration
            AuthResult lr = auth.loginUser(username, password, session);
            if (lr == AuthResult::Success) {
                res.set_content(
                    "{\"ok\":true,\"displayName\":" + jsonStr(session.displayName)
                    + ",\"preferredDailyHours\":" + to_string(session.preferredDailyHours) + "}",
                    "application/json");
            } else {
                res.set_content("{\"ok\":true,\"message\":\"Registered! Please log in.\"}", "application/json");
            }
        } else {
            res.set_content(
                "{\"ok\":false,\"message\":" + jsonStr(describeAuthResult(ar)) + "}",
                "application/json");
        }
    });

    // ── POST /api/logout ────────────────────────────────────────────────────
    srv->Post("/api/logout", [&](const httplib::Request&, httplib::Response& res) {
        withCors(res);
        auth.logout(session);
        if (student) { delete student; student = nullptr; }
        if (engine)  { delete engine;  engine  = nullptr; }
        res.set_content("{\"ok\":true}", "application/json");
    });

    // ── GET /api/status ─────────────────────────────────────────────────────
    srv->Get("/api/status", [&](const httplib::Request&, httplib::Response& res) {
        withCors(res);
        // Use the live student->dailyHoursAvailable when a plan is active so the
        // browser always shows the value that was actually used to build the plan,
        // not the potentially-stale preferredDailyHours that was loaded at login.
        float activeDailyHours = (student && session.isLoggedIn)
            ? student->dailyHoursAvailable
            : session.preferredDailyHours;
        string json = "{\"ok\":true"
                    + string(",\"loggedIn\":") + (session.isLoggedIn ? "true" : "false")
                    + ",\"username\":"            + jsonStr(session.username)
                    + ",\"displayName\":"         + jsonStr(session.displayName)
                    + ",\"preferredDailyHours\":" + to_string(activeDailyHours)
                    + "}";
        res.set_content(json, "application/json");
    });

    // ── GET /api/topics ─────────────────────────────────────────────────────
    srv->Get("/api/topics", [&](const httplib::Request&, httplib::Response& res) {
        withCors(res);
        if (!student) { res.set_content("{\"topics\":[]}", "application/json"); return; }
        string json = "{\"topics\":[";
        bool first = true;
        for (int si = 0; si < student->subjectCount; si++) {
            Subject* sub = student->subjects[si];
            for (int ti = 0; ti < sub->topicCount; ti++) {
                Topic* t = sub->topics[ti];
                if (!first) json += ",";
                first = false;
                // Build prereqs array: [{id, name}]
                string prereqs_json = "[";
                for (int pi = 0; pi < t->prereqCount; pi++) {
                    if (pi > 0) prereqs_json += ",";
                    Topic* pre = student->findTopic(t->prereqIds[pi]);
                    prereqs_json += "{\"id\":"   + to_string(t->prereqIds[pi])
                                  + ",\"name\":" + jsonStr(pre ? pre->name : "Unknown")
                                  + ",\"completed\":" + (pre && pre->completed ? "true" : "false")
                                  + "}";
                }
                prereqs_json += "]";
                // Build unlocks array: [{id, name}] — topics that list this topic as a prereq
                string unlocks_json = "[";
                bool firstU = true;
                for (int si2 = 0; si2 < student->subjectCount; si2++) {
                    Subject* sub2 = student->subjects[si2];
                    for (int ti2 = 0; ti2 < sub2->topicCount; ti2++) {
                        Topic* t2 = sub2->topics[ti2];
                        for (int pi2 = 0; pi2 < t2->prereqCount; pi2++) {
                            if (t2->prereqIds[pi2] == t->id) {
                                if (!firstU) unlocks_json += ",";
                                firstU = false;
                                unlocks_json += "{\"id\":"   + to_string(t2->id)
                                              + ",\"name\":" + jsonStr(t2->name)
                                              + "}";
                            }
                        }
                    }
                }
                unlocks_json += "]";
                json += "{\"id\":"             + to_string(t->id)
                      + ",\"name\":"           + jsonStr(t->name)
                      + ",\"subject\":"        + jsonStr(sub->name)
                      + ",\"subjectExam\":"    + jsonStr(fmtTm(sub->examDate))
                      + ",\"estimatedHours\":" + to_string(t->estimatedHours)
                      + ",\"difficulty\":"     + to_string(t->difficulty)
                      + ",\"completed\":"      + (t->completed ? "true" : "false")
                      + ",\"prereqs\":"        + prereqs_json
                      + ",\"unlocks\":"        + unlocks_json
                      + "}";
            }
        }
        json += "]}";
        res.set_content(json, "application/json");
    });

    // ── GET /api/plan ────────────────────────────────────────────────────────
    srv->Get("/api/plan", [&](const httplib::Request&, httplib::Response& res) {
        withCors(res);
        if (!engine) {
            res.set_content("{\"sessions\":[],\"totalDays\":0}", "application/json");
            return;
        }

        const DoublyLinkedList& plan = engine->getPlan();
        string json = "{\"totalDays\":" + to_string(plan.getTotalDays()) + ",\"sessions\":[";
        bool firstS = true;

        time_t now = time(nullptr);
        tm today{};
        tm* tmp = localtime(&now);
        if (tmp) today = *tmp;
        today.tm_hour = 0; today.tm_min = 0; today.tm_sec = 0; today.tm_isdst = -1;
        mktime(&today);

        DLLNode* node = plan.getFrontNode();
        int sessIdx = 1;
        while (node) {
            DailySession* ds = node->dailySession;
            char dateBuf[12];
            strftime(dateBuf, sizeof(dateBuf), "%Y-%m-%d", &ds->scheduledDate);

            string status = "Planned";
            string statusClass = "planned";
            if (ds->sessionController) {
                switch (ds->sessionController->getStatus()) {
                    case SessionStatus::InProgress: status = "In Progress"; statusClass = "inprog";     break;
                    case SessionStatus::Completed:  status = "Completed";   statusClass = "completed";  break;
                    case SessionStatus::Missed:     status = "Missed";      statusClass = "missed";     break;
                    default: break;
                }
            }

            string topics_json = "[";
            bool firstT = true;
            for (int ti = 0; ti < ds->assignedTopicCount; ti++) {
                Topic* t = ds->assignedTopics[ti];
                if (!firstT) topics_json += ",";
                firstT = false;
                topics_json += "{\"id\":"        + to_string(t->id)
                             + ",\"name\":"      + jsonStr(t->name)
                             + ",\"completed\":" + (t->completed ? "true" : "false")
                             + ",\"hours\":"     + to_string(ds->allocatedHours[ti])
                             + "}";
            }
            topics_json += "]";

            if (!firstS) json += ",";
            firstS = false;
            int realId = ds->sessionController ? ds->sessionController->getSessionId() : sessIdx;
            json += "{\"id\":"           + to_string(realId)
                  + ",\"date\":"         + jsonStr(string(dateBuf))
                  + ",\"plannedHours\":" + to_string(ds->cumulativeHours)
                  + ",\"status\":"       + jsonStr(status)
                  + ",\"statusClass\":"  + jsonStr(statusClass)
                  + ",\"topics\":"       + topics_json
                  + "}";
            sessIdx++;
            node = node->nextNode;
        }
        json += "]}";
        res.set_content(json, "application/json");
    });

    // ── POST /api/build-plan ─────────────────────────────────────────────────
    srv->Post("/api/build-plan", [&](const httplib::Request&, httplib::Response& res) {
        withCors(res);
        if (!engine) {
            res.set_content("{\"ok\":false,\"message\":\"No plan engine initialised.\"}", "application/json");
            return;
        }
        try {
            tm today = todayMidnight();
            engine->buildPlan(today);
            int days = engine->getPlan().getTotalDays();
            res.set_content("{\"ok\":true,\"message\":\"Plan rebuilt — " + to_string(days) + " days scheduled.\"}", "application/json");
        } catch (const exception& e) {
            res.set_content("{\"ok\":false,\"message\":" + jsonStr(e.what()) + "}", "application/json");
        }
    });

    // ── POST /api/setup  ─────────────────────────────────────────────────────
    srv->Post("/api/setup", [&](const httplib::Request& req, httplib::Response& res) {
        withCors(res);
        string body = req.body;

        // Clean up previous state to allow fresh rebuilds from the frontend
        if (engine)  { delete engine; engine = nullptr; }
        if (student) { delete student; student = nullptr; }

        string dhStr = parseJsonField(body, "dailyHours");
        float dh = dhStr.empty() ? 6.0f : stof(dhStr);
        student = new Student(1, session.displayName, dh);

        size_t s_idx = body.find("\"subjects\"");
        if (s_idx != string::npos) {
            size_t arr_start = body.find('[', s_idx);
            size_t arr_end = body.rfind(']');
            if (arr_start != string::npos && arr_end != string::npos) {
                string s_arr = body.substr(arr_start, arr_end - arr_start);

                int globalSubjId = 101;
                int globalTopicId = 1;

                size_t examPos = 0;
                while ((examPos = s_arr.find("\"examDate\"", examPos)) != string::npos) {
                    // Start of this subject object
                    size_t subjStart = s_arr.rfind("{\"name\"", examPos);
                    if (subjStart == string::npos) subjStart = s_arr.rfind("\"name\"", examPos);

                    // Find the bounds for the NEXT subject (so we don't accidentally grab its name)
                    size_t nextExam = s_arr.find("\"examDate\"", examPos + 1);
                    size_t subjEnd = s_arr.length();
                    if (nextExam != string::npos) {
                        subjEnd = s_arr.rfind("{\"name\"", nextExam);
                        if (subjEnd == string::npos) subjEnd = s_arr.rfind("\"name\"", nextExam);
                    }

                    // Slice out JUST this subject's block
                    string subjChunk = s_arr.substr(subjStart, subjEnd - subjStart);

                    string sname = parseJsonField(subjChunk, "name");
                    string sexam = parseJsonField(subjChunk, "examDate");

                    tm examDate = todayMidnight();
                    int y, m, d;
                    if (sscanf(sexam.c_str(), "%d-%d-%d", &y, &m, &d) == 3) {
                        examDate.tm_year = y - 1900;
                        examDate.tm_mon = m - 1;
                        examDate.tm_mday = d;
                        mktime(&examDate);
                    }

                    Subject* sub = new Subject(globalSubjId++, sname, examDate);

                    size_t t_start = subjChunk.find("\"topics\"");
                    if (t_start != string::npos) {
                        size_t t_pos = t_start;
                        while ((t_pos = subjChunk.find("{\"name\"", t_pos)) != string::npos) {
                            size_t t_end = subjChunk.find("}", t_pos);
                            string topicChunk = subjChunk.substr(t_pos, t_end - t_pos);

                            string tname = parseJsonField(topicChunk, "name");
                            string thrsStr = parseJsonField(topicChunk, "estimatedHours");
                            string tdiffStr = parseJsonField(topicChunk, "difficulty");

                            float thrs = thrsStr.empty() ? 2.0f : stof(thrsStr);
                            int tdiff = tdiffStr.empty() ? 3 : stoi(tdiffStr);

                            sub->addTopic(new Topic(globalTopicId++, tname, tdiff, thrs, sub->id));
                            t_pos = t_end;
                        }
                    }
                    student->addSubject(sub);
                    examPos = nextExam != string::npos ? nextExam : examPos + 1;
                }
            }
        }

        engine = new PlannerEngine(student);
        // Second pass: wire prerequisites now that all topics have IDs.
        // Build a name->id lookup per subject for resolving prereq names.
        {
            size_t ep2 = 0;
            int subjIdx2 = 0;
            size_t examPos2 = 0;
            // Re-iterate subjects to find prereq arrays
            string s_arr2;
            {
                size_t s_idx2 = body.find("\"subjects\"");
                if (s_idx2 != string::npos) {
                    size_t as2 = body.find('[', s_idx2);
                    size_t ae2 = body.rfind(']');
                    if (as2 != string::npos && ae2 != string::npos)
                        s_arr2 = body.substr(as2, ae2 - as2);
                }
            }
            if (!s_arr2.empty()) {
                // Build flat name->topicId map across all subjects
                unordered_map<string, int> nameToId;
                for (int si = 0; si < student->subjectCount; si++) {
                    Subject* sub = student->subjects[si];
                    for (int ti = 0; ti < sub->topicCount; ti++)
                        nameToId[sub->topics[ti]->name] = sub->topics[ti]->id;
                }
                // Walk subjects again, find "prerequisites" arrays per topic
                // Topics are in order: subject 0 topic 0, subject 0 topic 1, …
                int topicFlat = 0;
                size_t ep3 = 0;
                while ((ep3 = s_arr2.find("\"examDate\"", ep3)) != string::npos) {
                    size_t sStart = s_arr2.rfind("{\"name\"", ep3);
                    if (sStart == string::npos) { ep3++; continue; }
                    size_t nextExam2 = s_arr2.find("\"examDate\"", ep3 + 1);
                    size_t sEnd2 = nextExam2 != string::npos
                        ? s_arr2.rfind("{\"name\"", nextExam2)
                        : s_arr2.length();
                    string sChunk = s_arr2.substr(sStart, sEnd2 - sStart);
                    // Walk topics in this subject
                    size_t tp3 = sChunk.find("\"topics\"");
                    if (tp3 != string::npos) {
                        size_t tpos3 = tp3;
                        while ((tpos3 = sChunk.find("{\"name\"", tpos3)) != string::npos) {
                            // Find closing brace of this topic object (handles nested arrays)
                            int depth = 0;
                            size_t tend3 = tpos3;
                            while (tend3 < sChunk.size()) {
                                if (sChunk[tend3] == '{') depth++;
                                else if (sChunk[tend3] == '}') { depth--; if (depth == 0) break; }
                                tend3++;
                            }
                            string tChunk = sChunk.substr(tpos3, tend3 - tpos3);
                            // Find this topic's id by name
                            string tname3 = parseJsonField(tChunk, "name");
                            auto it = nameToId.find(tname3);
                            if (it != nameToId.end()) {
                                int tid3 = it->second;
                                Topic* tp = student->findTopic(tid3);
                                // Parse prerequisites array: ["Name1","Name2",...]
                                size_t preqArr = tChunk.find("\"prerequisites\"");
                                if (preqArr != string::npos && tp) {
                                    size_t arrS = tChunk.find('[', preqArr);
                                    size_t arrE = tChunk.find(']', arrS);
                                    if (arrS != string::npos && arrE != string::npos) {
                                        string preqStr = tChunk.substr(arrS + 1, arrE - arrS - 1);
                                        // Extract each quoted name
                                        size_t qp = 0;
                                        while ((qp = preqStr.find('"', qp)) != string::npos) {
                                            size_t qend = preqStr.find('"', qp + 1);
                                            if (qend == string::npos) break;
                                            string pname = preqStr.substr(qp + 1, qend - qp - 1);
                                            auto pit = nameToId.find(pname);
                                            if (pit != nameToId.end() && pit->second != tid3)
                                                tp->addPrerequisite(pit->second);
                                            qp = qend + 1;
                                        }
                                    }
                                }
                            }
                            tpos3 = tend3 + 1;
                        }
                    }
                    ep3 = nextExam2 != string::npos ? nextExam2 : ep3 + 1;
                }
            }
        }
        try {
            engine->buildPlan(todayMidnight());
            // Persist the daily hours the user just confirmed in the setup wizard.
            // This fixes the mismatch where the plan uses the new value but the
            // CSV still holds the old preferred hours from a previous session.
            if (session.isLoggedIn) {
                UserRecord* rec = auth.store().find(session.username);
                if (rec) {
                    rec->preferredDailyHours = student->dailyHoursAvailable;
                    auth.store().update(*rec);
                    // Keep the live session in sync too so /api/status reflects it.
                    session.preferredDailyHours = student->dailyHoursAvailable;
                }
            }
            res.set_content("{\"ok\":true,\"message\":\"Plan generated successfully!\"}", "application/json");
        } catch (const exception& e) {
            res.set_content("{\"ok\":false,\"message\":" + jsonStr(e.what()) + "}", "application/json");
        }
    });

    // ── POST /api/save-plan ──────────────────────────────────────────
    // Saves BOTH the subject/topic roster (with each topic's completed flag
    // and prerequisites) and the session schedule. Earlier versions only
    // saved the schedule, which is why loading a plan back used to come out
    // wrong or empty — the topics it referenced were never actually saved.
    srv->Post("/api/save-plan", [&](const httplib::Request& req, httplib::Response& res) {
        withCors(res);
        if (!engine || !student) {
            res.set_content("{\"ok\":false,\"message\":\"No plan to save. Build a plan first.\"}", "application/json");
            return;
        }
        string uname = session.isLoggedIn ? session.username : string("default");
        string studentFile = "study_data_" + uname + ".dat";
        string planFile     = "study_plan_"  + uname + ".dat";

        bool okStudent = student->saveToFile(studentFile);
        bool okPlan    = engine->saveToFile(planFile);

        if (okStudent && okPlan) {
            res.set_content("{\"ok\":true,\"file\":" + jsonStr(planFile) + ",\"message\":\"Plan saved.\"}", "application/json");
        } else {
            res.set_content("{\"ok\":false,\"message\":\"Failed to write file(s). Check permissions.\"}", "application/json");
        }
    });

    // ── POST /api/load-plan ─────────────────────────────────────────
    // Restores a previously-saved plan for the logged-in user. Unlike the
    // old version, this no longer requires Setup to have been run first —
    // it (re)builds the Student/PlannerEngine itself from the saved data,
    // so it can be called straight from the setup screen.
    srv->Post("/api/load-plan", [&](const httplib::Request& req, httplib::Response& res) {
        withCors(res);
        if (!session.isLoggedIn) {
            res.set_content("{\"ok\":false,\"message\":\"Not logged in.\"}", "application/json");
            return;
        }

        string studentFile = "study_data_" + session.username + ".dat";
        string planFile     = "study_plan_"  + session.username + ".dat";

        Student* newStudent = new Student(1, session.displayName, session.preferredDailyHours);
        if (!newStudent->loadFromFile(studentFile)) {
            delete newStudent;
            res.set_content("{\"ok\":false,\"message\":\"No saved plan found for this account. Build and save a plan first.\"}", "application/json");
            return;
        }

        PlannerEngine* newEngine = new PlannerEngine(newStudent);
        if (!newEngine->loadFromFile(planFile)) {
            delete newEngine;
            delete newStudent;
            res.set_content("{\"ok\":false,\"message\":\"Subjects loaded but the saved session schedule is missing or corrupt.\"}", "application/json");
            return;
        }

        if (engine)  { delete engine;  engine  = nullptr; }
        if (student) { delete student; student = nullptr; }
        student = newStudent;
        engine  = newEngine;
        session.preferredDailyHours = student->dailyHoursAvailable;

        int days = engine->getPlan().getTotalDays();
        res.set_content("{\"ok\":true,\"message\":\"Plan loaded — " + to_string(days) + " sessions restored.\"}", "application/json");
    });

    // ── POST /api/mark-done  body: {"topicId":N} ────────────────────────────
    srv->Post("/api/mark-done", [&](const httplib::Request& req, httplib::Response& res) {
        withCors(res);
        if (!engine) {
            res.set_content("{\"ok\":false,\"message\":\"No engine.\"}", "application/json");
            return;
        }
        string tidStr = parseJsonField(req.body, "topicId");
        if (tidStr.empty()) {
            res.set_content("{\"ok\":false,\"message\":\"Missing topicId.\"}", "application/json");
            return;
        }
        int topicId = stoi(tidStr);
        tm today = todayMidnight();
        CompletionResult cr = engine->markTopicDone(topicId, today);
        bool accepted = PlannerEngine::isAccepted(cr);
        string msg = PlannerEngine::describeCompletionResult(cr);

        // Persist updated stats — fetch current session count so we never overwrite it with -1
        if (accepted && student) {
            int done = 0;
            for (int si = 0; si < student->subjectCount; si++)
                for (int ti = 0; ti < student->subjects[si]->topicCount; ti++)
                    if (student->subjects[si]->topics[ti]->completed) done++;
            int doneSessions = 0;
            UserRecord* rec = auth.store().find(session.username);
            if (rec) doneSessions = rec->totalSessionsCompleted;
            auth.updateStats(session.username, done, doneSessions, student->dailyHoursAvailable);
        }
        res.set_content(
            "{\"ok\":" + string(accepted ? "true" : "false")
            + ",\"message\":" + jsonStr(msg) + "}",
            "application/json"
        );
    });

    // ── POST /api/undo-topic  body: {"topicId":N} ───────────────────────────
    // Reverses an accidental "Mark Done" click.
    srv->Post("/api/undo-topic", [&](const httplib::Request& req, httplib::Response& res) {
        withCors(res);
        if (!engine) {
            res.set_content("{\"ok\":false,\"message\":\"No engine.\"}", "application/json");
            return;
        }
        string tidStr = parseJsonField(req.body, "topicId");
        if (tidStr.empty()) {
            res.set_content("{\"ok\":false,\"message\":\"Missing topicId.\"}", "application/json");
            return;
        }
        int topicId = stoi(tidStr);
        tm today = todayMidnight();
        bool ok = engine->undoTopicDone(topicId, today);

        if (ok && student) {
            int done = 0;
            for (int si = 0; si < student->subjectCount; si++)
                for (int ti = 0; ti < student->subjects[si]->topicCount; ti++)
                    if (student->subjects[si]->topics[ti]->completed) done++;
            int doneSessions = 0;
            UserRecord* rec = auth.store().find(session.username);
            if (rec) doneSessions = rec->totalSessionsCompleted;
            auth.updateStats(session.username, done, doneSessions, student->dailyHoursAvailable);
        }

        res.set_content(
            "{\"ok\":" + string(ok ? "true" : "false")
            + ",\"message\":" + jsonStr(ok ? "Topic marked as not done." : "That topic wasn't completed, nothing to undo.") + "}",
            "application/json"
        );
    });

    // ── POST /api/session-start  body: {"sessionId":N} ──────────────────────
    srv->Post("/api/session-start", [&](const httplib::Request& req, httplib::Response& res) {
        withCors(res);
        if (!engine) {
            res.set_content("{\"ok\":false,\"message\":\"No engine.\"}", "application/json");
            return;
        }
        string sidStr = parseJsonField(req.body, "sessionId");
        if (sidStr.empty()) {
            res.set_content("{\"ok\":false,\"message\":\"Missing sessionId.\"}", "application/json");
            return;
        }
        try {
            engine->startSession(stoi(sidStr), todayMidnight());
            res.set_content("{\"ok\":true,\"message\":\"Session started.\"}", "application/json");
        } catch (const exception& e) {
            res.set_content("{\"ok\":false,\"message\":" + jsonStr(e.what()) + "}", "application/json");
        }
    });

    // ── POST /api/session-complete  body: {"sessionId":N,"actualHours":N,"focusScore":N} ──
    srv->Post("/api/session-complete", [&](const httplib::Request& req, httplib::Response& res) {
        withCors(res);
        if (!engine) {
            res.set_content("{\"ok\":false,\"message\":\"No engine.\"}", "application/json");
            return;
        }
        string sidStr = parseJsonField(req.body, "sessionId");
        if (sidStr.empty()) {
            res.set_content("{\"ok\":false,\"message\":\"Missing sessionId.\"}", "application/json");
            return;
        }
        string ahStr = parseJsonField(req.body, "actualHours");
        string fsStr = parseJsonField(req.body, "focusScore");
        float actualHours = ahStr.empty() ? 0.0f : stof(ahStr);
        int focusScore     = fsStr.empty() ? 80   : stoi(fsStr);
        try {
            engine->completeSession(stoi(sidStr), todayMidnight(), actualHours, focusScore);
            res.set_content("{\"ok\":true,\"message\":\"Session completed.\"}", "application/json");
        } catch (const exception& e) {
            res.set_content("{\"ok\":false,\"message\":" + jsonStr(e.what()) + "}", "application/json");
        }
    });

    // ── POST /api/session-missed  body: {"sessionId":N} ─────────────────────
    srv->Post("/api/session-missed", [&](const httplib::Request& req, httplib::Response& res) {
        withCors(res);
        if (!engine) {
            res.set_content("{\"ok\":false,\"message\":\"No engine.\"}", "application/json");
            return;
        }
        string sidStr = parseJsonField(req.body, "sessionId");
        if (sidStr.empty()) {
            res.set_content("{\"ok\":false,\"message\":\"Missing sessionId.\"}", "application/json");
            return;
        }
        engine->markSessionMissed(stoi(sidStr));
        res.set_content("{\"ok\":true,\"message\":\"Session marked as missed.\"}", "application/json");
    });

    // ── POST /api/session-undo  body: {"sessionId":N} ───────────────────────
    // Steps a session's status back one stage — undoes an accidental Start /
    // Complete / Mark Missed click.
    srv->Post("/api/session-undo", [&](const httplib::Request& req, httplib::Response& res) {
        withCors(res);
        if (!engine) {
            res.set_content("{\"ok\":false,\"message\":\"No engine.\"}", "application/json");
            return;
        }
        string sidStr = parseJsonField(req.body, "sessionId");
        if (sidStr.empty()) {
            res.set_content("{\"ok\":false,\"message\":\"Missing sessionId.\"}", "application/json");
            return;
        }
        engine->undoSessionStatus(stoi(sidStr));
        res.set_content("{\"ok\":true,\"message\":\"Session status reverted.\"}", "application/json");
    });

    // ── GET /api/graph ───────────────────────────────────────────────────────
    // Returns every node and its outgoing edges (prereq -> dependent direction).
    srv->Get("/api/graph", [&](const httplib::Request&, httplib::Response& res) {
        withCors(res);
        if (!student) {
            res.set_content("{\"nodes\":[],\"edges\":[]}", "application/json");
            return;
        }
        // Build node list
        string nodes_json = "[";
        bool firstN = true;
        for (int si = 0; si < student->subjectCount; si++) {
            Subject* sub = student->subjects[si];
            for (int ti = 0; ti < sub->topicCount; ti++) {
                Topic* t = sub->topics[ti];
                if (!firstN) nodes_json += ",";
                firstN = false;
                nodes_json += "{\"id\":"         + to_string(t->id)
                            + ",\"name\":"        + jsonStr(t->name)
                            + ",\"subject\":"     + jsonStr(sub->name)
                            + ",\"difficulty\":"  + to_string(t->difficulty)
                            + ",\"hours\":"       + to_string(t->estimatedHours)
                            + ",\"completed\":"   + (t->completed ? "true" : "false")
                            + ",\"prereqCount\":" + to_string(t->prereqCount)
                            + "}";
            }
        }
        nodes_json += "]";
        // Build edge list: each prereq relationship is an edge FROM prereq TO dependent
        string edges_json = "[";
        bool firstE = true;
        for (int si = 0; si < student->subjectCount; si++) {
            Subject* sub = student->subjects[si];
            for (int ti = 0; ti < sub->topicCount; ti++) {
                Topic* t = sub->topics[ti];
                for (int pi = 0; pi < t->prereqCount; pi++) {
                    if (!firstE) edges_json += ",";
                    firstE = false;
                    edges_json += "{\"from\":" + to_string(t->prereqIds[pi])
                                + ",\"to\":"   + to_string(t->id)
                                + "}";
                }
            }
        }
        edges_json += "]";
        res.set_content("{\"nodes\":" + nodes_json + ",\"edges\":" + edges_json + "}",
                        "application/json");
    });

    // ── GET /api/account ────────────────────────────────────────────────────
    srv->Get("/api/account", [&](const httplib::Request&, httplib::Response& res) {
        withCors(res);
        if (!session.isLoggedIn) {
            res.set_content("{\"ok\":false,\"message\":\"Not logged in.\"}", "application/json");
            return;
        }
        UserRecord* r = auth.store().find(session.username);
        if (!r) {
            res.set_content("{\"ok\":false,\"message\":\"User record not found.\"}", "application/json");
            return;
        }
        int doneTopics = 0, totalTopics = 0;
        if (student) {
            for (int si = 0; si < student->subjectCount; si++) {
                totalTopics += student->subjects[si]->topicCount;
                for (int ti = 0; ti < student->subjects[si]->topicCount; ti++)
                    if (student->subjects[si]->topics[ti]->completed) doneTopics++;
            }
        }
        float activeDailyHours = student ? student->dailyHoursAvailable : r->preferredDailyHours;

        char createdBuf[32] = "Unknown";
        if (tm* ct = localtime(&r->createdAt))
            strftime(createdBuf, sizeof(createdBuf), "%Y-%m-%d %H:%M", ct);
        char lastLoginBuf[32] = "First session";
        if (r->lastLogin > 0) {
            if (tm* lt = localtime(&r->lastLogin))
                strftime(lastLoginBuf, sizeof(lastLoginBuf), "%Y-%m-%d %H:%M", lt);
        }

        // Build subjects summary
        string subjs_json = "[";
        bool firstSub = true;
        if (student) {
            for (int si = 0; si < student->subjectCount; si++) {
                Subject* sub = student->subjects[si];
                int subDone = 0;
                for (int ti = 0; ti < sub->topicCount; ti++)
                    if (sub->topics[ti]->completed) subDone++;
                char examBuf[16];
                tm tmpExam = sub->examDate;
                strftime(examBuf, sizeof(examBuf), "%Y-%m-%d", &tmpExam);
                if (!firstSub) subjs_json += ",";
                firstSub = false;
                subjs_json += "{\"name\":"         + jsonStr(sub->name)
                            + ",\"examDate\":"      + jsonStr(string(examBuf))
                            + ",\"topicsDone\":"    + to_string(subDone)
                            + ",\"topicsTotal\":"   + to_string(sub->topicCount)
                            + "}";
            }
        }
        subjs_json += "]";

        string json = "{\"ok\":true"
            + string(",\"username\":"          ) + jsonStr(r->username)
            + ",\"displayName\":"               + jsonStr(r->displayName)
            + ",\"createdAt\":"                 + jsonStr(string(createdBuf))
            + ",\"lastLogin\":"                 + jsonStr(string(lastLoginBuf))
            + ",\"loginCount\":"                + to_string(r->loginCount)
            + ",\"topicsDone\":"                + to_string(doneTopics)
            + ",\"topicsTotal\":"               + to_string(totalTopics)
            + ",\"sessionsDone\":"              + to_string(r->totalSessionsCompleted)
            + ",\"activeDailyHours\":"          + to_string(activeDailyHours)
            + ",\"savedDailyHours\":"           + to_string(r->preferredDailyHours)
            + ",\"subjects\":"                  + subjs_json
            + "}";
        res.set_content(json, "application/json");
    });
    srv->Post("/api/chat", [&](const httplib::Request& req, httplib::Response& res) {
        withCors(res);
        string msg = parseJsonField(req.body, "message");
        if (msg.empty()) {
            res.set_content("{\"reply\":\"\",\"message\":\"Empty message.\"}", "application/json");
            return;
        }
        // Lazy-start the chatbot on first use
        if (!chatbot.isRunning()) {
            auto lr = chatbot.launch(student, "study_chatbot.py");
            if (lr != ChatbotLaunchResult::Success) {
                string err = StudyChatbot::describeLaunchResult(lr);
                res.set_content("{\"reply\":\"\",\"message\":" + jsonStr(err) + "}", "application/json");
                return;
            }
        }
        string reply = chatbot.chat(msg);
        res.set_content("{\"reply\":" + jsonStr(reply) + "}", "application/json");
    });
}

// ── start / stop ──────────────────────────────────────────────────────────────

bool HttpServer::start(int port) {
    auto* srv = new httplib::Server();
    serverPtr = srv;
    registerRoutes();

    if (!srv->bind_to_port("localhost", port)) {
        delete srv;
        serverPtr = nullptr;
        return false;
    }

    running = true;
    auto* t = new std::thread([srv]() { srv->listen_after_bind(); });
    threadHandle = t;
    return true;
}

void HttpServer::stop() {
    if (serverPtr) {
        static_cast<httplib::Server*>(serverPtr)->stop();
    }
    if (threadHandle) {
        auto* t = static_cast<std::thread*>(threadHandle);
        if (t->joinable()) t->join();
        delete t;
        threadHandle = nullptr;
    }
    if (serverPtr) {
        delete static_cast<httplib::Server*>(serverPtr);
        serverPtr = nullptr;
    }
    running = false;
}