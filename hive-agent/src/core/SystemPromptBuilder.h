#pragma once
#include <string>

/// Compose the stable instructions for all three CLI session types.
class SystemPromptBuilder {
  public:
    static std::string compose(const std::string& role, bool shared_brain);
    static std::string getSecondBrainSection();
    static std::string getReservedAgentDirsSection();
    static std::string getExternalContentSecuritySection();
};
