#include <AI/AIChat.hpp>
#include <gtest/gtest.h>
#ifdef SendMessage
#undef SendMessage
#endif

namespace
{
using namespace eighty;
using Backend = AIChat::Backend;

TEST(AIChat, ProfilesRoundTripWithoutChangingOtherProviders)
{
    ThreadRegistry threads(2);
    HttpClient http(threads);
    AIChat chat(http, {});
    chat.SetBackend(Backend::CustomCli);
    EXPECT_FALSE(chat.IsAvailable());
    EXPECT_FALSE(chat.SupportsImages());
    chat.SetProfile(Backend::CustomCli, {"my cli", "--text", "--file {image}"});
    AIChat restored(http, {});
    restored.LoadProfiles(chat.SaveProfiles());
    restored.SetBackend(Backend::CustomCli);
    EXPECT_TRUE(restored.IsAvailable());
    EXPECT_TRUE(restored.SupportsImages());
    EXPECT_EQ(restored.Profile(Backend::CustomCli).command, "my cli");
    EXPECT_EQ(restored.Profile(Backend::CustomCli).args, "--text");
    EXPECT_EQ(restored.Profile(Backend::CodexCli).command, "codex");
    EXPECT_EQ(restored.Profile(Backend::ClaudeCli).command, "claude");
    restored.SetBackend(Backend::GeminiCli);
    EXPECT_FALSE(restored.SupportsImages());
    restored.SetBackend(Backend::AnthropicApi);
    EXPECT_FALSE(restored.IsAvailable());
}

TEST(AIChat, RejectsShellOperatorsBeforeStartingAProcess)
{
    ThreadRegistry threads(2);
    HttpClient http(threads);
    AIChat chat(http, {});
    chat.SetBackend(Backend::CustomCli);
    chat.SetProfile(Backend::CustomCli, {"custom", "arg | other", {}});
    auto result = chat.SendMessage("test");
    EXPECT_FALSE(result.ok);
    EXPECT_NE(result.error.find("shell operators"), std::string::npos);
}
}
