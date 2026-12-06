// cpp-httplib first: it brings winsock2 before anything includes windows.h.
#include "SXC/ThirdParty/httplib/httplib.h"

#include "SXC/Web/Web.h"

#include <atomic>
#include <cstdarg>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <deque>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <random>
#include <thread>
#include <vector>
#include <shellapi.h>
#include "SXC/Api/sxc_world.h"
#include "SXC/Data/Data.h"
#include "SXC/Settings/Settings.h"
#include "SXC/ThirdParty/imgui/imgui.h"
#include "SXC/Ui/Ui.h"

namespace SXC::WorldApi {
    const sxc_world_api* Api();
}

namespace {
    constexpr auto kJobTimeout = std::chrono::seconds(3);
    constexpr const char* kJson = "application/json; charset=utf-8";

    // --- settings (main thread only) ----------------------------------------------------------------------------------

    SXC::Settings::Bool& Enabled() {
        static SXC::Settings::Bool s("Web", "Enabled", false, "Web tools server",
                                     "A server on this computer only (127.0.0.1) for the tool pages in a browser beside the "
                                     "game (kb: web-tools). Client -> Web shows the address.");
        return s;
    }

    SXC::Settings::Int& Port() {
        static SXC::Settings::Int s("Web", "Port", 8780, 1024, 65535, "Web tools port", "The port the server listens on.");
        return s;
    }

    SXC::Settings::String& Pages() {
        static SXC::Settings::String s("Web", "Pages", "", "Web pages folder",
                                       "Empty: SXC\\www beside the client (deployed with it). A folder of your own - the "
                                       "repo's client\\SXC\\Web\\www - to edit pages without deploying.");
        return s;
    }

    SXC::Settings::String& Token() {
        static SXC::Settings::String s("Web", "Token", "", nullptr,
                                       "The pages' key to the server (in their address). Made once; delete it for a new one.");
        return s;
    }

    // --- the server's state ---------------------------------------------------------------------------------------------

    struct Reply {
        int status = 200;
        std::string body;
        std::string type = kJson;
    };

    struct Job {
        std::function<void(Reply&)> work;
        Reply reply;
        std::promise<void> done;
    };

    std::mutex s_jobsMutex;
    std::deque<std::shared_ptr<Job>> s_jobs;

    std::mutex s_eventMutex;
    std::condition_variable s_eventCv;
    uint64_t s_eventSequence = 0;
    std::string s_tablesEvent = "{}";
    bool s_stopping = false;
    std::atomic<int> s_streams{ 0 };
    std::atomic<uint32_t> s_requests{ 0 };

    // Set before the thread starts, fixed while it runs.
    httplib::Server* s_server = nullptr;
    std::thread* s_thread = nullptr;
    int s_port = 0;
    std::string s_token;
    std::string s_root;

    std::string s_error;
    int s_failedPort = 0;           // bind failed for this port: no retry until the port or the switch changes
    std::vector<uint32_t> s_generations;

    struct ReadoutEntry {
        std::string name, help;
        SXC::Web::Readout fill;
    };
    std::vector<ReadoutEntry> s_readouts;
    std::vector<ReadoutEntry> s_commands;

    // --- JSON -------------------------------------------------------------------------------------------------------------

    void Append(std::string& out, const char* format, ...) {
        char buffer[256];
        va_list args;
        va_start(args, format);
        const int n = std::vsnprintf(buffer, sizeof(buffer), format, args);
        va_end(args);

        if (n > 0) {
            out.append(buffer, std::min<size_t>(static_cast<size_t>(n), sizeof(buffer) - 1));
        }
    }

    const char* TypeName(SXC::Data::FieldType type) {
        using T = SXC::Data::FieldType;

        switch (type) {
            case T::Id: return "id";
            case T::Int: return "int";
            case T::Uint: return "uint";
            case T::Float: return "float";
            case T::Bool: return "bool";
            case T::Flags: return "flags";
            case T::Enum: return "enum";
            case T::String: return "string";
            case T::Text: return "text";
            case T::Color: return "color";
            case T::ForeignKey: return "reference";
            case T::Path: return "path";
            default: return "?";
        }
    }

    // One element of a field as JSON.
    std::string ValueOf(const SXC::Data::Row& row, const SXC::Data::Field& field, int index, uint32_t element) {
        using T = SXC::Data::FieldType;

        if (field.IsString()) {
            return SXC::Web::Quote(row.String(index, element));
        }

        if (field.IsFloat()) {
            return SXC::Web::Number(row.Float(index, element));
        }

        if (field.IsSigned() || field.type == T::ForeignKey) {
            return std::to_string(row.Int(index, element));
        }

        return std::to_string(row.Uint(index, element));
    }

    std::string TablesList() {
        std::string out = "[";

        for (size_t i = 0; i < SXC::Data::TableCount(); i++) {
            SXC::Data::Table* t = SXC::Data::TableAt(i);
            out += i ? "," : "";
            out += "{\"name\":" + SXC::Web::Quote(t->Name());
            Append(out, ",\"rows\":%u,\"generation\":%u,\"changes\":%s,\"undo\":%s,\"redo\":%s,\"loaded\":%s", t->RowCount(),
                   t->Generation(), t->HasChanges() ? "true" : "false", t->CanUndo() ? "true" : "false", t->CanRedo() ? "true" : "false",
                   t->Loaded() ? "true" : "false");
            out += ",\"description\":" + SXC::Web::Quote(t->GetSchema().GetDescription());
            out += ",\"status\":" + SXC::Web::Quote(t->Status()) + "}";
        }

        return out + "]";
    }

    std::string TableJson(SXC::Data::Table& t) {
        const SXC::Data::Schema& schema = t.GetSchema();
        std::string out = "{\"name\":" + SXC::Web::Quote(t.Name());
        Append(out, ",\"generation\":%u,\"changes\":%s,\"undo\":%s,\"redo\":%s", t.Generation(), t.HasChanges() ? "true" : "false",
               t.CanUndo() ? "true" : "false", t.CanRedo() ? "true" : "false");
        out += ",\"description\":" + SXC::Web::Quote(schema.GetDescription());
        out += ",\"path\":" + SXC::Web::Quote(schema.FilePath());
        out += ",\"fields\":[";

        for (size_t f = 0; f < schema.FieldCount(); f++) {
            const SXC::Data::Field& field = schema.FieldAt(f);
            out += f ? "," : "";
            out += "{\"name\":" + SXC::Web::Quote(field.name);
            out += ",\"type\":" + SXC::Web::Quote(TypeName(field.type));
            Append(out, ",\"count\":%u,\"vector\":%s,\"readOnly\":%s,\"hidden\":%s", field.count, field.vector ? "true" : "false",
                   field.readOnly ? "true" : "false", field.hidden ? "true" : "false");
            out += ",\"label\":" + SXC::Web::Quote(field.label);
            out += ",\"tooltip\":" + SXC::Web::Quote(field.tooltip);
            out += ",\"group\":" + SXC::Web::Quote(field.group);
            out += ",\"min\":" + SXC::Web::Number(field.min) + ",\"max\":" + SXC::Web::Number(field.max);
            out += ",\"default\":" + SXC::Web::Number(field.fallback);

            if (field.type == SXC::Data::FieldType::Color) {
                out += ",\"colorFormat\":";
                out += field.colorFormat == SXC::Data::ColorFormat::Rgb ? "\"rgb\"" : field.colorFormat == SXC::Data::ColorFormat::Argb ? "\"argb\"" : "\"float3\"";
            }

            if (!field.target.empty()) {
                out += ",\"target\":" + SXC::Web::Quote(field.target) + ",\"display\":" + SXC::Web::Quote(field.display);
            }

            for (const auto* list : { &field.values, &field.bits }) {
                out += list == &field.values ? ",\"values\":[" : ",\"bits\":[";

                for (size_t v = 0; v < list->size(); v++) {
                    out += v ? "," : "";
                    out += "{\"value\":" + SXC::Web::Number((*list)[v].value) + ",\"name\":" + SXC::Web::Quote((*list)[v].name) + "}";
                }

                out += "]";
            }

            out += "}";
        }

        out += "],\"rows\":[";

        for (uint32_t r = 0; r < t.RowCount(); r++) {
            const SXC::Data::Row row = t.At(r);
            out += r ? ",[" : "[";

            for (size_t f = 0; f < schema.FieldCount(); f++) {
                const SXC::Data::Field& field = schema.FieldAt(f);
                out += f ? "," : "";

                if (field.count == 1) {
                    out += ValueOf(row, field, static_cast<int>(f), 0);
                } else {
                    out += "[";

                    for (uint32_t e = 0; e < field.count; e++) {
                        out += e ? "," : "";
                        out += ValueOf(row, field, static_cast<int>(f), e);
                    }

                    out += "]";
                }
            }

            out += "]";
        }

        return out + "]}";
    }

    void Error(Reply& r, int status, const std::string& message) {
        r.status = status;
        r.body = "{\"error\":" + SXC::Web::Quote(message) + "}";
    }

    // --- requests ---------------------------------------------------------------------------------------------------------

    std::string Param(const httplib::Request& req, const char* name) {
        return req.has_param(name) ? req.get_param_value(name) : std::string();
    }

    // Queues `work` for the main thread and waits for its reply.
    void OnMain(httplib::Response& res, std::function<void(Reply&)> work) {
        s_requests++;
        auto job = std::make_shared<Job>();
        job->work = std::move(work);
        std::future<void> done = job->done.get_future();
        {
            std::lock_guard<std::mutex> lock(s_jobsMutex);
            s_jobs.push_back(job);
        }

        if (done.wait_for(kJobTimeout) != std::future_status::ready) {
            res.status = 503;
            res.set_content("{\"error\":\"the client didn't answer in time (a loading screen?)\"}", kJson);
            return;
        }

        res.status = job->reply.status;
        res.set_content(job->reply.body, job->reply.type);
    }

    // A table request: `work` runs on the main thread with the named table (404 without it).
    void WithTable(const httplib::Request& req, httplib::Response& res, std::function<void(SXC::Data::Table&, Reply&)> work) {
        const std::string name = Param(req, "name");
        OnMain(res, [name, work](Reply& r) {
            SXC::Data::Table* t = SXC::Data::Get(name.c_str());

            if (!t) {
                Error(r, 404, "no table " + name);
                return;
            }

            work(*t, r);
        });
    }

    // One element of a row's field from text; 0, or an HTTP status with the reason.
    int SetField(SXC::Data::Table& t, uint32_t id, const std::string& fieldName, uint32_t element, const std::string& value, std::string& error) {
        const SXC::Data::Schema& schema = t.GetSchema();
        const int index = schema.IndexOf(fieldName.c_str());
        SXC::Data::Row row = t.Find(id);

        if (index < 0 || !row) {
            error = index < 0 ? "no field " + fieldName : "no row " + std::to_string(id);
            return 404;
        }

        const SXC::Data::Field& field = schema.FieldAt(static_cast<size_t>(index));

        if (element >= field.count || field.type == SXC::Data::FieldType::Id || field.readOnly) {
            error = fieldName + " is not editable";
            return 400;
        }

        if (field.IsString()) {
            row.SetString(index, element, value.c_str());
        } else if (field.IsFloat()) {
            row.SetFloat(index, element, std::strtof(value.c_str(), nullptr));
        } else if (field.IsSigned() || field.type == SXC::Data::FieldType::ForeignKey) {
            row.SetInt(index, element, static_cast<int32_t>(std::strtol(value.c_str(), nullptr, 10)));
        } else {
            row.SetUint(index, element, static_cast<uint32_t>(std::strtoul(value.c_str(), nullptr, 0)));
        }

        return 0;
    }

    // POST /api/batch: several edits as one job and one undo step per table they touch (kb: web-ui) - "+ bone" adds a
    // bone and its rule, and undoes as one. `ops`: a line per edit, fields tab-separated and each percent-encoded:
    //   add <table> <ref>                                   a new row; later lines name its id as @ref
    //   set <table> <id|@ref> <field> <element> <value>
    //   setref <table> <id|@ref> <field> <element> <ref>    the field set to @ref's id
    //   remove <table> <id|@ref>
    // Replies { ok, ids: { ref: id } }; stops at the first failing line (the lines before it stay, as one step).
    void Batch(const std::string& ops, Reply& r) {
        std::vector<SXC::Data::Table*> grouped;
        std::vector<std::pair<std::string, uint32_t>> refs;
        const auto refOf = [&refs](const std::string& name) -> uint32_t {
            for (const auto& p : refs) if (p.first == name) return p.second;
            return 0;
        };
        const auto idOf = [&](const std::string& text) -> uint32_t {
            return !text.empty() && text[0] == '@' ? refOf(text.substr(1)) : static_cast<uint32_t>(std::strtoul(text.c_str(), nullptr, 10));
        };
        std::string error;
        int status = 0;
        size_t lineNo = 0;

        for (size_t start = 0; start < ops.size() && !status; lineNo++) {
            size_t end = ops.find('\n', start);
            if (end == std::string::npos) end = ops.size();
            std::vector<std::string> f;

            for (size_t a = start; a <= end;) {
                size_t tab = ops.find('\t', a);
                if (tab == std::string::npos || tab > end) tab = end;
                f.push_back(httplib::decode_uri_component(ops.substr(a, tab - a)));   // the page's encodeURIComponent
                a = tab + 1;
            }

            start = end + 1;
            if (f.empty() || f[0].empty()) continue;
            SXC::Data::Table* t = f.size() > 1 ? SXC::Data::Get(f[1].c_str()) : nullptr;

            if (!t) {
                status = 404;
                error = "no table " + (f.size() > 1 ? f[1] : std::string());
                break;
            }

            if (std::find(grouped.begin(), grouped.end(), t) == grouped.end()) {
                t->BeginGroup();
                grouped.push_back(t);
            }

            if (f[0] == "add" && f.size() >= 3) {
                refs.emplace_back(f[2], t->Add().Id());
            } else if ((f[0] == "set" || f[0] == "setref") && f.size() >= 6) {
                const std::string value = f[0] == "setref" ? std::to_string(refOf(f[5])) : f[5];
                status = SetField(*t, idOf(f[2]), f[3], static_cast<uint32_t>(std::strtoul(f[4].c_str(), nullptr, 10)), value, error);
            } else if (f[0] == "remove" && f.size() >= 3) {
                const SXC::Data::Row row = t->Find(idOf(f[2]));
                if (row) t->Remove(row.Index()); else { status = 404; error = "no row " + f[2]; }
            } else {
                status = 400;
                error = "line " + std::to_string(lineNo + 1) + ": unknown edit " + f[0];
            }
        }

        for (SXC::Data::Table* t : grouped) {
            t->EndGroup();
        }

        if (status) {
            Error(r, status, "batch line " + std::to_string(lineNo) + ": " + error);
            return;
        }

        r.body = "{\"ok\":true,\"ids\":{";
        for (size_t i = 0; i < refs.size(); i++) r.body += (i ? "," : "") + SXC::Web::Quote(refs[i].first) + ":" + std::to_string(refs[i].second);
        r.body += "}}";
    }

    void Ok(SXC::Data::Table& t, Reply& r, const std::string& extra = std::string()) {
        r.body = "{\"ok\":true";
        Append(r.body, ",\"generation\":%u", t.Generation());
        r.body += extra + "}";
    }

    void Routes(httplib::Server& s) {
        s.Get("/api/info", [](const httplib::Request&, httplib::Response& res) {
            OnMain(res, [](Reply& r) {
                r.body = "{\"client\":\"XLClient (SXC)\",\"readouts\":[";

                for (size_t i = 0; i < s_readouts.size(); i++) {
                    r.body += i ? "," : "";
                    r.body += "{\"name\":" + SXC::Web::Quote(s_readouts[i].name) + ",\"help\":" + SXC::Web::Quote(s_readouts[i].help) + "}";
                }

                r.body += "]}";
            });
        });

        s.Get("/api/tables", [](const httplib::Request&, httplib::Response& res) {
            OnMain(res, [](Reply& r) { r.body = TablesList(); });
        });

        s.Get("/api/table", [](const httplib::Request& req, httplib::Response& res) {
            WithTable(req, res, [](SXC::Data::Table& t, Reply& r) { r.body = TableJson(t); });
        });

        s.Post("/api/table/set", [](const httplib::Request& req, httplib::Response& res) {
            const uint32_t id = static_cast<uint32_t>(std::strtoul(Param(req, "id").c_str(), nullptr, 10));
            const std::string fieldName = Param(req, "field");
            const uint32_t element = static_cast<uint32_t>(std::strtoul(Param(req, "element").c_str(), nullptr, 10));
            const std::string value = Param(req, "value");
            WithTable(req, res, [id, fieldName, element, value](SXC::Data::Table& t, Reply& r) {
                std::string error;
                const int status = SetField(t, id, fieldName, element, value, error);

                if (status) {
                    Error(r, status, error);
                    return;
                }

                Ok(t, r);
            });
        });

        s.Post("/api/batch", [](const httplib::Request& req, httplib::Response& res) {
            const std::string ops = Param(req, "ops");
            OnMain(res, [ops](Reply& r) { Batch(ops, r); });
        });

        s.Post("/api/table/add", [](const httplib::Request& req, httplib::Response& res) {
            WithTable(req, res, [](SXC::Data::Table& t, Reply& r) {
                const SXC::Data::Row row = t.Add();
                Ok(t, r, ",\"id\":" + std::to_string(row.Id()));
            });
        });

        s.Post("/api/table/remove", [](const httplib::Request& req, httplib::Response& res) {
            const uint32_t id = static_cast<uint32_t>(std::strtoul(Param(req, "id").c_str(), nullptr, 10));
            WithTable(req, res, [id](SXC::Data::Table& t, Reply& r) {
                const SXC::Data::Row row = t.Find(id);

                if (!row) {
                    Error(r, 404, "no row " + std::to_string(id));
                    return;
                }

                t.Remove(row.Index());
                Ok(t, r);
            });
        });

        s.Post("/api/table/undo", [](const httplib::Request& req, httplib::Response& res) {
            WithTable(req, res, [](SXC::Data::Table& t, Reply& r) {
                if (t.CanUndo()) {
                    t.Undo();
                }

                Ok(t, r);
            });
        });

        s.Post("/api/table/redo", [](const httplib::Request& req, httplib::Response& res) {
            WithTable(req, res, [](SXC::Data::Table& t, Reply& r) {
                if (t.CanRedo()) {
                    t.Redo();
                }

                Ok(t, r);
            });
        });

        s.Post("/api/table/save", [](const httplib::Request& req, httplib::Response& res) {
            WithTable(req, res, [](SXC::Data::Table& t, Reply& r) {
                std::string error;

                if (!t.Save(&error)) {
                    Error(r, 500, "not saved: " + error);
                    return;
                }

                Ok(t, r);
            });
        });

        s.Post("/api/table/reload", [](const httplib::Request& req, httplib::Response& res) {
            WithTable(req, res, [](SXC::Data::Table& t, Reply& r) {
                t.Reload();
                Ok(t, r);
            });
        });

        s.Get("/api/readout", [](const httplib::Request& req, httplib::Response& res) {
            const std::string name = Param(req, "name"), arg = Param(req, "arg");
            OnMain(res, [name, arg](Reply& r) {
                for (const ReadoutEntry& e : s_readouts) {
                    if (e.name == name) {
                        r.body = e.fill(arg);
                        return;
                    }
                }

                Error(r, 404, "no readout " + name);
            });
        });

        s.Post("/api/command", [](const httplib::Request& req, httplib::Response& res) {
            const std::string name = Param(req, "name"), arg = Param(req, "arg");
            OnMain(res, [name, arg](Reply& r) {
                for (const ReadoutEntry& e : s_commands) {
                    if (e.name == name) {
                        r.body = e.fill(arg);
                        return;
                    }
                }

                Error(r, 404, "no command " + name);
            });
        });

        // Server-sent events: the tables' generations whenever one changes (and at once on connecting), a comment every
        // 10 s otherwise so dead connections are noticed.
        s.Get("/api/events", [](const httplib::Request&, httplib::Response& res) {
            s_streams++;
            res.set_header("Cache-Control", "no-store");
            res.set_chunked_content_provider(
                "text/event-stream",
                [last = ~0ull](size_t, httplib::DataSink& sink) mutable {
                    std::string message;
                    {
                        std::unique_lock<std::mutex> lock(s_eventMutex);
                        s_eventCv.wait_for(lock, std::chrono::seconds(10), [&] { return s_stopping || s_eventSequence != last; });

                        if (s_stopping) {
                            return false;
                        }

                        if (s_eventSequence != last) {
                            last = s_eventSequence;
                            message = "event: tables\ndata: " + s_tablesEvent + "\n\n";
                        } else {
                            message = ": alive\n\n";
                        }
                    }

                    return sink.write(message.data(), message.size());
                },
                [](bool) { s_streams--; });
        });
    }

    // --- starting and stopping (main thread) ------------------------------------------------------------------------------

    std::string ClientFolder() {
        char path[MAX_PATH] = {};
        GetModuleFileNameA(nullptr, path, MAX_PATH);
        std::string folder = path;
        const size_t slash = folder.find_last_of("\\/");
        return slash == std::string::npos ? std::string(".") : folder.substr(0, slash);
    }

    std::string MakeToken() {
        std::random_device device;
        std::string token;

        for (int i = 0; i < 4; i++) {
            Append(token, "%08x", static_cast<unsigned>(device()));
        }

        return token;
    }

    void Stop() {
        if (!s_server) {
            return;
        }

        {
            std::lock_guard<std::mutex> lock(s_eventMutex);
            s_stopping = true;
        }

        s_eventCv.notify_all();
        s_server->stop();
        // Requests waiting for the main thread (which is here) get an answer now.
        {
            std::lock_guard<std::mutex> lock(s_jobsMutex);

            for (const auto& job : s_jobs) {
                Error(job->reply, 503, "the server is stopping");
                job->done.set_value();
            }

            s_jobs.clear();
        }

        s_thread->join();
        delete s_thread;
        delete s_server;
        s_thread = nullptr;
        s_server = nullptr;
    }

    void Start() {
        if (Token().Get().empty()) {
            Token().Set(MakeToken().c_str());
        }

        s_token = Token().Get();
        s_port = Port().Get();
        s_root = Pages().Get().empty() ? ClientFolder() + "\\SXC\\www" : Pages().Get();
        s_stopping = false;
        s_error.clear();

        auto* server = new httplib::Server();
        server->new_task_queue = [] { return new httplib::ThreadPool(16); };
        server->set_default_headers({ { "Cache-Control", "no-store" } });

        // Only for pages of this server: the Host header is ours (no DNS rebinding), a cross-site Origin is refused, and
        // every API call carries the token.
        server->set_pre_routing_handler([](const httplib::Request& req, httplib::Response& res) {
            const std::string host = req.get_header_value("Host");
            const std::string port = std::to_string(s_port);

            if (host != "127.0.0.1:" + port && host != "localhost:" + port) {
                res.status = 403;
                res.set_content("{\"error\":\"wrong host\"}", kJson);
                return httplib::Server::HandlerResponse::Handled;
            }

            const std::string origin = req.get_header_value("Origin");

            if (!origin.empty() && origin != "http://" + host) {
                res.status = 403;
                res.set_content("{\"error\":\"cross-site request\"}", kJson);
                return httplib::Server::HandlerResponse::Handled;
            }

            if (req.path.rfind("/api/", 0) == 0) {
                const std::string token = req.has_param("token") ? req.get_param_value("token") : req.get_header_value("X-SXC-Token");

                if (token != s_token) {
                    res.status = 401;
                    res.set_content("{\"error\":\"wrong or missing token: open the page from the overlay (Client -> Web)\"}", kJson);
                    return httplib::Server::HandlerResponse::Handled;
                }
            }

            return httplib::Server::HandlerResponse::Unhandled;
        });

        Routes(*server);

        if (!server->set_mount_point("/", s_root)) {
            s_error = "no pages folder at " + s_root + " (the API works; see Settings > Web)";
        }

        if (!server->bind_to_port("127.0.0.1", s_port)) {
            s_error = "port " + std::to_string(s_port) + " is taken (Settings > Web: another port)";
            s_failedPort = s_port;
            delete server;
            return;
        }

        s_failedPort = 0;
        s_server = server;
        s_thread = new std::thread([server] { server->listen_after_bind(); });
    }

    // Every table's generation; an event for the pages when one changed.
    void NoticeTables() {
        std::vector<uint32_t> generations(SXC::Data::TableCount());

        for (size_t i = 0; i < generations.size(); i++) {
            generations[i] = SXC::Data::TableAt(i)->Generation();
        }

        if (generations == s_generations) {
            return;
        }

        s_generations = generations;
        std::string event = "{";

        for (size_t i = 0; i < generations.size(); i++) {
            SXC::Data::Table* t = SXC::Data::TableAt(i);
            event += i ? "," : "";
            event += SXC::Web::Quote(t->Name());
            Append(event, ":{\"generation\":%u,\"changes\":%s,\"undo\":%s,\"redo\":%s}", t->Generation(), t->HasChanges() ? "true" : "false",
                   t->CanUndo() ? "true" : "false", t->CanRedo() ? "true" : "false");
        }

        event += "}";
        {
            std::lock_guard<std::mutex> lock(s_eventMutex);
            s_tablesEvent = std::move(event);
            s_eventSequence++;
        }

        s_eventCv.notify_all();
    }

    std::string Url(const char* page = nullptr) {
        return "http://127.0.0.1:" + std::to_string(s_server ? s_port : Port().Get()) + "/" + (page ? page : "") + "?token=" + Token().Get();
    }

    void OpenUrl(const std::string& url) {
        ShellExecuteA(nullptr, "open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    }

    std::string PlayerReadout(const std::string&) {
        const sxc_world_api* api = SXC::WorldApi::Api();
        sxc_world_snapshot s{};
        s.struct_size = sizeof(s);
        api->snapshot(&s);

        if (!s.in_world) {
            return "{\"inWorld\":false}";
        }

        std::string out = "{\"inWorld\":true";
        Append(out, ",\"map\":%d,\"position\":[%s,%s,%s],\"outdoors\":%s", s.map_id, SXC::Web::Number(s.player_position.x).c_str(),
               SXC::Web::Number(s.player_position.y).c_str(), SXC::Web::Number(s.player_position.z).c_str(), s.outdoors ? "true" : "false");
        out += ",\"zone\":" + SXC::Web::Quote(s.zone_text ? s.zone_text : "");
        out += ",\"subzone\":" + SXC::Web::Quote(s.subzone_text ? s.subzone_text : "");
        Append(out, ",\"weather\":{\"type\":%d,\"intensity\":%s}}", s.weather_type, SXC::Web::Number(s.weather_intensity).c_str());
        return out;
    }
}

namespace SXC::Web {
    std::string Quote(const std::string& text) {
        std::string out = "\"";

        for (const char ch : text) {
            const unsigned char c = static_cast<unsigned char>(ch);

            switch (c) {
                case '"': out += "\\\""; break;
                case '\\': out += "\\\\"; break;
                case '\n': out += "\\n"; break;
                case '\r': out += "\\r"; break;
                case '\t': out += "\\t"; break;
                default:
                    if (c < 0x20) {
                        Append(out, "\\u%04x", c);
                    } else {
                        out += ch;
                    }
            }
        }

        return out + "\"";
    }

    std::string Number(double value) {
        if (!std::isfinite(value)) {
            return "null";
        }

        char buffer[32];
        std::snprintf(buffer, sizeof(buffer), "%.9g", value);
        return buffer;
    }

    void AddReadout(const char* name, const char* help, Readout fill) {
        for (ReadoutEntry& e : s_readouts) {
            if (e.name == name) {
                e.help = help ? help : "";
                e.fill = fill;
                return;
            }
        }

        s_readouts.push_back(ReadoutEntry{ name, help ? help : "", fill });
    }

    void AddCommand(const char* name, const char* help, Command run) {
        for (ReadoutEntry& e : s_commands) {
            if (e.name == name) {
                e.help = help ? help : "";
                e.fill = run;
                return;
            }
        }

        s_commands.push_back(ReadoutEntry{ name, help ? help : "", run });
    }

    void Tick() {
        static bool s_registered;

        if (!s_registered) {
            s_registered = true;
            Pages();
            AddReadout("player", "The player: map, position, zone, outdoors, the weather.", PlayerReadout);
        }

        const bool wanted = Enabled().Get();

        if (s_server && (!wanted || Port().Get() != s_port)) {
            Stop();
        }

        if (!wanted) {
            s_failedPort = 0;
        } else if (!s_server && Port().Get() != s_failedPort) {
            Start();
        }

        if (!s_server) {
            return;
        }

        std::deque<std::shared_ptr<Job>> jobs;
        {
            std::lock_guard<std::mutex> lock(s_jobsMutex);
            jobs.swap(s_jobs);
        }

        for (const auto& job : jobs) {
            job->work(job->reply);
            job->done.set_value();
        }

        NoticeTables();
    }

    void DrawPanel(void*) {
        ImGui::TextWrapped("The tool pages in a browser beside the game (kb: web-tools): live both ways, on this computer only.");
        bool on = Enabled().Get();

        if (ImGui::Checkbox("Server on", &on)) {
            Enabled().Set(on);
        }

        SXC::Ui::ItemTooltip("Settings > Web: the port, the pages folder.");

        if (s_server) {
            ImGui::SameLine();
            ImGui::TextColored(ImVec4(0.5f, 0.9f, 0.5f, 1.0f), "running on port %d", s_port);
            const std::string url = Url();
            ImGui::TextDisabled("%s", url.c_str());

            if (ImGui::Button("Open in the browser")) {
                OpenUrl(url);
            }

            ImGui::SameLine();

            if (ImGui::Button("Copy the address")) {
                ImGui::SetClipboardText(url.c_str());
            }

            SXC::Ui::ItemTooltip("The address holds the token: pages without it are refused. Keep it to yourself.");
            ImGui::TextDisabled("pages: %s", s_root.c_str());
            ImGui::TextDisabled("%d page(s) listening, %u requests", s_streams.load(), s_requests.load());
        }

        if (!s_error.empty()) {
            ImGui::TextColored(ImVec4(1.0f, 0.6f, 0.3f, 1.0f), "%s", s_error.c_str());
        }
    }

    std::string PageUrl(const char* page) {
        return Url(page);
    }

    void DrawPageLink(const char* page, const char* what) {
        ImGui::PushID(page ? page : "index");
        ImGui::TextDisabled("%s on the web page", what ? what : "More");
        ImGui::SameLine();

        if (!Enabled().Get()) {
            if (ImGui::SmallButton("Start the web tools")) {
                Enabled().Set(true);
            }

            SXC::Ui::ItemTooltip("Turns on the web tools' server (Settings > Web); then the page opens from here.");
        } else if (!s_server) {
            ImGui::TextColored(ImVec4(1.0f, 0.6f, 0.3f, 1.0f), "%s", s_error.empty() ? "starting..." : "server failed: Client -> Web");
        } else {
            const std::string url = Url(page);

            if (ImGui::SmallButton("Open")) {
                OpenUrl(url);
            }

            ImGui::SameLine();

            if (ImGui::SmallButton("Copy address")) {
                ImGui::SetClipboardText(url.c_str());
            }

            SXC::Ui::ItemTooltip("The address holds the token: pages without it are refused. Keep it to yourself.");
        }

        ImGui::Separator();
        ImGui::PopID();
    }

    void DrawSidebar() {
        ImGui::PushID("SxcWebSidebar");
        bool on = Enabled().Get();

        if (ImGui::Checkbox("Web tools", &on)) {
            Enabled().Set(on);
        }

        SXC::Ui::ItemTooltip("The tool pages in a browser beside the game (Client -> Web for details; Settings > Web for the port and folder).");

        if (s_server) {
            const std::string url = Url();
            const float half = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) * 0.5f;

            if (ImGui::Button("Open", ImVec2(half, 0.0f))) {
                OpenUrl(url);
            }

            ImGui::SameLine();

            if (ImGui::Button("Copy", ImVec2(half, 0.0f))) {
                ImGui::SetClipboardText(url.c_str());
            }

            SXC::Ui::ItemTooltip("Copies the address with its token.");
        } else if (on && !s_error.empty()) {
            ImGui::TextColored(ImVec4(1.0f, 0.6f, 0.3f, 1.0f), "failed");
            SXC::Ui::ItemTooltip("%s", s_error.c_str());
        }

        ImGui::PopID();
    }
}
