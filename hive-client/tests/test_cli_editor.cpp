// Exercise GTK selections and profile round trips against the hub validator.
#include "CliEditor.h"
#include "hivemind/CliProfile.h"
#include <cassert>

using Json = nlohmann::json;
int main() {
    auto app = Gtk::Application::create("org.hivemind.EditorTest", Gio::Application::Flags::NON_UNIQUE);
    app->register_application();
    const auto initial = hivemind::cli::profile({
        {"engine","codex"},{"model","alpha"},{"effort","high"},{"features",{{"skills","native"}}},
        {"approval","on-request"},{"sandbox","danger-full-access"}});
    Json catalog = Json::array({{{"id","alpha"},{"levels",{"low","high"}}},
                                {{"id","beta"},{"levels",{"medium"}}}});
    hive::CliEditor editor(Json{{"cli",initial},{"cli_status",{{"models",catalog}}}});
    assert(editor.profile() == initial);
    auto* model = dynamic_cast<Gtk::ComboBoxText*>(editor.get_first_child()->get_next_sibling());
    assert(model);
    auto* effort = dynamic_cast<Gtk::ComboBoxText*>(model->get_next_sibling());
    assert(effort && !effort->get_has_entry());
    assert(!model->get_entry()->get_editable());
    auto invalid = initial;
    invalid["effort"] = "high in";
    hive::CliEditor repaired(Json{{"cli",invalid},{"cli_status",{{"models",catalog}}}});
    assert(repaired.profile()["effort"] == "");
    hive::CliEditor offline(Json{{"cli",initial}});
    assert(offline.profile() == initial);
    model->set_active(1);
    assert(editor.profile()["model"] == "beta" && editor.profile()["effort"] == "");
    effort->set_active(1);
    assert(editor.profile()["effort"] == "medium");
    for (unsigned index : {1u,2u,0u}) {
        editor.engine.set_selected(index);
        auto saved = hivemind::cli::profile(editor.profile());
        if (!index) assert(saved == initial);
        else {
            assert(saved.at("engine") == (index == 1 ? "icarus" : "kimi"));
            assert(!saved.contains("sandbox"));
            assert(saved.at("model") == "" && saved.at("effort") == "");
        }
        hive::CliEditor reopened(Json{{"cli",saved}});
        assert(reopened.profile() == saved);
    }
}
