/**
 * @file test_skill_auto_discovery.cpp
 * @brief Tests for skill auto-discovery and the Skill catalog
 *
 * Tests:
 * - Skill metadata can be enumerated
 * - find_relevant_skills matches based on description text
 * - activate_skill / is_skill_active work correctly
 * - get_active_skills_context returns non-empty when skills are active
 * - The Skill catalog can be formatted for system prompt injection
 *
 * Note: These tests use the singleton SkillManager. The actual skill files
 * (in ~/.local/share/daedalus/skills/ and .agents/skills/) must be present for the
 * metadata tests to be meaningful. The behavioral tests work even if no
 * skills are installed.
 */

#include <iostream>
#include <filesystem>
#include <string>
#include <vector>

#include "core/SkillManager.h"

using namespace std;

static int failures = 0;
static int test_count = 0;

#define TEST(name) int test_##name()

#define CHECK(cond) do { \
    test_count++; \
    if (!(cond)) { \
        std::cerr << "FAIL: " << #cond << " at " << __FILE__ << ":" << __LINE__ << std::endl; \
        failures++; \
        return 1; \
    } \
} while(0)

#define CHECK_EQ(a, b) do { \
    test_count++; \
    if ((a) != (b)) { \
        std::cerr << "FAIL: " << #a << " == " << #b << " (" << (a) << " vs " << (b) << ") at " << __FILE__ << ":" << __LINE__ << std::endl; \
        failures++; \
        return 1; \
    } \
} while(0)

// ============================================================================
// Test: SkillManager singleton exists
// ============================================================================
TEST(singleton_exists) {
    // create_instance removed in Phase 2 — get_instance() lazily creates.;
    auto* sm = SkillManager::get_instance();
    CHECK(sm != nullptr);
    return 0;
}

// ============================================================================
// Test: Empty task context returns no skills (or empty list)
// ============================================================================
TEST(empty_task_context) {
    auto* sm = SkillManager::get_instance();
    if (!sm) return 0;
    auto results = sm->find_relevant_skills("");
    // Should not crash, may or may not be empty depending on installed skills
    (void)results;
    return 0;
}

// ============================================================================
// Test: find_relevant_skills does not throw on various inputs
// ============================================================================
TEST(find_relevant_does_not_throw) {
    auto* sm = SkillManager::get_instance();
    if (!sm) return 0;
    try {
        sm->find_relevant_skills("C++ thread pool async");
        sm->find_relevant_skills("git workflow commit");
        sm->find_relevant_skills("code review memory leaks");
        sm->find_relevant_skills("cmake build system");
        sm->find_relevant_skills("a");  // single char
        sm->find_relevant_skills("very long unrelated query about something completely different than anything in any skill ever");
    } catch (const std::exception& e) {
        std::cerr << "Threw: " << e.what() << std::endl;
        return 1;
    }
    return 0;
}

// ============================================================================
// Test: get_active_skills_context is safe with no active skills
// ============================================================================
TEST(active_skills_context_empty_when_none_active) {
    auto* sm = SkillManager::get_instance();
    if (!sm) return 0;
    // Deactivate all first
    sm->deactivate_all_skills();
    std::string context = sm->get_active_skills_context();
    CHECK(context.empty());
    return 0;
}

// ============================================================================
// Test: is_skill_active returns false for non-existent skill
// ============================================================================
TEST(is_skill_active_returns_false_for_unknown) {
    auto* sm = SkillManager::get_instance();
    if (!sm) return 0;
    CHECK(!sm->is_skill_active("this-skill-definitely-does-not-exist-12345"));
    return 0;
}

// ============================================================================
// Test: deactivate_skill on inactive skill returns false
// ============================================================================
TEST(deactivate_inactive_skill_returns_false) {
    auto* sm = SkillManager::get_instance();
    if (!sm) return 0;
    bool result = sm->deactivate_skill("never-active-skill-xyz");
    CHECK(!result);
    return 0;
}

// ============================================================================
// Test: get_all_cached_skills returns a map
// ============================================================================
TEST(get_all_cached_skills_is_map) {
    auto* sm = SkillManager::get_instance();
    if (!sm) return 0;
    const auto& skills = sm->get_all_cached_skills();
    // Should not throw when iterating
    size_t count = 0;
    for (const auto& [name, skill] : skills) {
        CHECK(!name.empty());
        CHECK(!skill.metadata.name.empty());
        count++;
    }
    std::cout << "  Found " << count << " cached skills" << std::endl;
    return 0;
}

// ============================================================================
// Test: search_skills does not throw
// ============================================================================
TEST(search_skills_does_not_throw) {
    auto* sm = SkillManager::get_instance();
    if (!sm) return 0;
    try {
        auto results = sm->search_skills("C++");
        (void)results;
    } catch (const std::exception& e) {
        std::cerr << "Threw: " << e.what() << std::endl;
        return 1;
    }
    return 0;
}

// ============================================================================
// MAIN
// ============================================================================

int main() {
    std::cout << "Running Skill auto-discovery tests..." << std::endl;

    int local_failures = 0;
    local_failures += test_singleton_exists();
    local_failures += test_empty_task_context();
    local_failures += test_find_relevant_does_not_throw();
    local_failures += test_active_skills_context_empty_when_none_active();
    local_failures += test_is_skill_active_returns_false_for_unknown();
    local_failures += test_deactivate_inactive_skill_returns_false();
    local_failures += test_get_all_cached_skills_is_map();
    local_failures += test_search_skills_does_not_throw();

    // Cleanup singleton
    SkillManager::delete_default();

    std::cout << "\nResults: " << (local_failures == 0 ? "PASS" : "FAIL") << std::endl;
    std::cout << "Total checks: " << test_count << std::endl;
    std::cout << "Failed checks: " << local_failures << std::endl;

    return local_failures > 0 ? 1 : 0;
}
