#pragma once

#include <string>

// The web tools (kb: web-tools): a small HTTP server in the client, so tool pages in a browser beside the game read
// and change it live. Off by default (Settings > Web); on 127.0.0.1 only; every /api/ request carries the session's
// token (the page's address has it; the overlay's Client -> Web panel shows and copies it).
//
// The server thread never touches the game: each request is queued and answered on the main thread in Tick, so no
// game system needs a lock. Pages come from a folder (SXC\www beside the client, or the setting Web / Pages).
//
// The API (JSON; parameters in the query or a form body):
//   GET  /api/info                          the client, the readouts
//   GET  /api/tables                        every cdbc table: name, rows, generation, unsaved changes
//   GET  /api/table?name=T                  its schema and rows
//   POST /api/table/set?name=T&id=&field=&element=&value=
//   POST /api/table/add?name=T  /remove?name=T&id=  /undo  /redo  /save  /reload
//   GET  /api/readout?name=R&arg=           a registered readout's JSON
//   POST /api/command?name=C&arg=           a registered command
//   GET  /api/events                        server-sent events: "tables" (every table's generation) on change
namespace SXC::Web {
    // Every frame (SXC::Startup's idle): starts and stops the server by the settings, answers queued requests,
    // notices tables that changed.
    void Tick();

    // A readout for pages and Claude (kb: debug-http): `fill` returns a JSON value, called on the main thread with the
    // request's `arg` (may be empty).
    using Readout = std::string (*)(const std::string& arg);
    void AddReadout(const char* name, const char* help, Readout fill);

    // A command: POST /api/command?name=C&arg=... runs `run` on the main thread; it returns a JSON value (an object with
    // "error" for a refusal).
    using Command = std::string (*)(const std::string& arg);
    void AddCommand(const char* name, const char* help, Command run);

    // JSON helpers for readouts.
    std::string Quote(const std::string& text);
    std::string Number(double value);

    // The overlay's Client -> Web panel.
    void DrawPanel(void*);

    // A page's address with the token; `page` is a file in the pages folder ("particles.html"), null for the index.
    std::string PageUrl(const char* page);

    // For a panel whose tool has a web page (kb: tools-overlay, "ImGui panel and web page"): one line at the top -
    // "<what> on the web page" with Open and Copy address, or, with the server off, a button that starts it.
    void DrawPageLink(const char* page, const char* what);

    // The sidebar's Web block: the server on or off, and the index page's Open and Copy.
    void DrawSidebar();
}
