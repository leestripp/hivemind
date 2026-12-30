// ============================================================================
// Per-teammate engine selection. See docs/cli-agents.md.
// ============================================================================
#pragma once
#include <gtkmm.h>
#include <nlohmann/json.hpp>
#include <map>
#include <array>

namespace hive {
class CliEditor : public Gtk::Box {
    using Json = nlohmann::json;
    Json saved_, status_;
    Gtk::ComboBoxText model_{true}, effort_;
    Gtk::DropDown approval_, sandbox_{Gtk::StringList::create({"Read only", "Workspace write", "Full access"})};
    const std::array<std::string, 3> sandboxes_{"read-only","workspace-write","danger-full-access"};
    std::vector<std::string> policies_;
    Json catalog_;
    bool loading_ = false;
    Gtk::Label info_;
    Gtk::Grid features_;
    std::map<std::string, Gtk::DropDown*> choices_;
    const std::array<std::string, 3> engines_{"codex", "icarus", "kimi"};
    const std::array<std::string, 4> modes_{"auto", "hive", "off", "native"};

  public:
    Gtk::DropDown engine{
        Gtk::StringList::create({"Codex", "Icarus", "Kimi Code"})};

    explicit CliEditor(const Json& agent)
        : Gtk::Box(Gtk::Orientation::VERTICAL, 6), saved_(agent.value("cli", Json::object())),
          status_(agent.value("cli_status", Json::object())) {
        for (unsigned i = 0; i < engines_.size(); ++i)
            if (saved_.value("engine", "") == engines_[i])
                engine.set_selected(i);
        model_.get_entry()->set_placeholder_text("CLI model ID (default if blank)");
        effort_.set_tooltip_text("Thinking level supplied by the selected CLI model");
        info_.set_wrap(true);
        info_.set_max_width_chars(42);
        append(*Gtk::make_managed<Gtk::Label>("Model and thinking level"));
        append(model_);
        append(effort_);
        append(*Gtk::make_managed<Gtk::Label>("Native command approvals and access"));
        append(approval_);
        sandbox_.set_tooltip_text("Full access lets Codex run commands with all rights of the agent account.");
        append(sandbox_);
        append(info_);
        auto* more = Gtk::make_managed<Gtk::Expander>("Tool and memory providers");
        more->set_child(features_);
        append(*more);
        int row = 0;
        for (auto [key, label] :
             std::map<std::string, std::string>{{"personal_memory", "Personal notes"},
                                                {"brain", "Shared brain"},
                                                {"skills", "Skills"},
                                                {"web_search", "Web search"},
                                                {"browser", "Browser"},
                                                {"secrets", "Vault"}}) {
            auto* choice = Gtk::make_managed<Gtk::DropDown>();
            choices_[key] = choice;
            features_.attach(*Gtk::make_managed<Gtk::Label>(label), 0, row);
            features_.attach(*choice, 1, row++);
        }
        engine.property_selected().signal_changed().connect([this] { refresh(); });
        model_.signal_changed().connect([this] { if (!loading_) levels(""); });
        refresh();
    }
    void refresh() {
        const auto& selected = engines_.at(engine.get_selected());
        loading_ = true;
        const bool current = saved_.value("engine", "") == selected;
        auto config = current ? saved_ : Json::object();
        auto live = status_.value("profile", Json::object());
        const bool matching = current && live.value("engine", selected) == selected;
        catalog_ = matching ? status_.value("models", Json::array()) : Json::array();
        model_.remove_all();
        model_.get_entry()->set_editable(catalog_.empty());
        for (const auto& item : catalog_) model_.append(item.value("id",""));
        if (!catalog_.empty()) model_.append("");  // Clear the model to use the CLI default.
        model_.get_entry()->set_text(config.value("model", ""));
        levels(config.value("effort",""));
        std::vector<Glib::ustring> labels;
        if (selected == "codex") {
            policies_ = {"never", "on-request"};
            labels = {"Never ask (no escalation)", "Ask on request"};
        } else if (selected == "icarus") {
            policies_ = {"auto", "ask"};
            labels = {"Auto-approve", "Ask first"};
        } else {
            policies_ = {"yolo","manual","auto"};
            labels = {"Ask when needed", "Always ask", "Never ask"};
        }
        approval_.set_model(Gtk::StringList::create(labels));
        approval_.set_selected(0);
        for (unsigned i=0; i<policies_.size(); ++i)
            if (config.value("approval","")==policies_[i]) approval_.set_selected(i);
        sandbox_.set_visible(selected=="codex");
        for (unsigned i=0; i<sandboxes_.size(); ++i)
            if (config.value("sandbox","workspace-write")==sandboxes_[i]) sandbox_.set_selected(i);
        std::string hint;
        if (current && status_.contains("error_code"))
            hint = "CLI setup failed (" + status_.value("error_code", "") + "). ";
        if (catalog_.empty()) hint += "Model choices appear once the CLI connects on the worker. ";
        info_.set_text(hint + "Blank fields use CLI defaults. Changes apply after the current turn.");
        loading_ = false;
        auto overrides = config.value("features", Json::object());
        for (auto& [key, choice] : choices_) {
            std::vector<Glib::ustring> modes = {"Auto · HiveMind", "HiveMind", "Off"};
            if (key == "skills" || (key == "personal_memory" && selected != "kimi") ||
                (key == "web_search" && selected != "icarus"))
                modes.emplace_back("Native");
            choice->set_model(Gtk::StringList::create(modes));
            choice->set_selected(0);
            for (unsigned i = 0; i < modes.size(); ++i)
                if (overrides.value(key, "auto") == modes_[i])
                    choice->set_selected(i);
        }
    }
    void levels(const std::string& value) {
        effort_.remove_all();
        effort_.append("CLI default");
        const auto id = model_.get_entry_text().raw();
        int selected = 0, count = 0;
        auto add = [&](const std::string& level) {
            if (level.empty()) return;
            effort_.append(level);
            ++count;
            if (level == value) selected = count;
        };
        for (const auto& row : catalog_)
            if (row.value("id","") == id)
                for (const auto& level : row.value("levels", Json::array()))
                    if (level.is_string()) add(level.get<std::string>());
        // Preserve the stored choice during a temporary disconnect.
        if (catalog_.empty() && !id.empty() && status_.value("error_code", "") != "effort_unavailable")
            add(value);
        effort_.set_active(selected);
        effort_.set_sensitive(count > 0);
    }
    Json profile() const {
        Json features = Json::object();
        for (auto& [key, choice] : choices_)
            if (choice->get_selected())
                features[key] = modes_.at(choice->get_selected());
        Json result = {{"engine", engines_.at(engine.get_selected())},
                {"model", model_.get_entry_text().raw()},
                {"effort", effort_.get_active_row_number() > 0 ? effort_.get_active_text().raw() : ""},
                {"features", features}, {"approval", policies_.at(approval_.get_selected())}};
        if (result["engine"] == "codex") result["sandbox"] = sandboxes_.at(sandbox_.get_selected());
        return result;
    }
};
} // namespace hive
