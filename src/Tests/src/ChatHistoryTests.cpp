#include <UI/ChatHistory.hpp>
#include <gtest/gtest.h>

TEST(ChatHistory, IntervieweeTurnsStayLocalAcrossLaterQuestions)
{
    eighty::ChatHistory history;
    history.AddMessage({"interviewee", "private first turn"});
    EXPECT_TRUE(history.ProviderMessages().empty());
    history.AddMessage({"user", "first question"});
    history.AddMessage({"assistant", "first reply"});
    history.AddMessage({"interviewee", "private second turn"});
    history.AddMessage({"user", "follow-up"});

    const auto request = history.ProviderMessages();
    ASSERT_EQ(request.size(), 3u);
    EXPECT_EQ(request[0].content, "first question");
    EXPECT_EQ(request[1].content, "first reply");
    EXPECT_EQ(request[2].content, "follow-up");
    EXPECT_EQ(history.ActiveMessages().size(), 5u);
    history.ClearActive();
    EXPECT_TRUE(history.ActiveMessages().empty());
}
