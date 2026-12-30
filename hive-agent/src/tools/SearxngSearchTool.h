#pragma once

#include "tools/BaseTool.h"

// The supervisor supplies the agent's granted SearXNG login.
class SearxngSearchTool : public BaseTool {
public:
    std::string get_name() const override { return "searxng_search"; }

    std::string get_description() const override {
        return "Search the web using the private SearXNG service. Returns titles, "
               "URLs and snippets. Use web_fetch to read a result URL.";
    }

    json get_definition() const override;

    json execute(const json& args, FileIO& file_io) override;
};
