#include <gtest/gtest.h>
#include <Db/DbStore.hpp>
#include <Db/Database.hpp>

using namespace eighty;

struct TestItem
{
    int64_t     id = 0;
    std::string name;
    int         value = 0;
};

static const auto kTestSchema = db::MakeSchema<TestItem>(
    "test_items", &TestItem::id,
    db::Col("name",  &TestItem::name,  "TEXT",    "NOT NULL"),
    db::Col("value", &TestItem::value, "INTEGER", "DEFAULT 0")
);

class DbStoreTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        sqlite3_open(":memory:", &db_);
        store_ = std::make_unique<db::DbStore<TestItem, decltype(kTestSchema)>>(db_, kTestSchema);
        store_->CreateTable();
    }

    void TearDown() override
    {
        store_.reset();
        sqlite3_close(db_);
    }

    sqlite3* db_ = nullptr;
    std::unique_ptr<db::DbStore<TestItem, decltype(kTestSchema)>> store_;
};

TEST_F(DbStoreTest, InsertAndGetAll)
{
    TestItem item;
    item.name  = "alpha";
    item.value = 42;

    int64_t id = store_->Insert(item);
    EXPECT_GT(id, 0);

    auto all = store_->GetAll();
    ASSERT_EQ(all.size(), 1u);
    EXPECT_EQ(all[0].name, "alpha");
    EXPECT_EQ(all[0].value, 42);
}

TEST_F(DbStoreTest, UpdateItem)
{
    TestItem item;
    item.name  = "beta";
    item.value = 10;
    item.id = store_->Insert(item);

    item.value = 20;
    store_->Update(item);

    auto result = store_->FindOne("id=?", item.id);
    ASSERT_EQ(result.id, item.id);
    EXPECT_EQ(result.value, 20);
}

TEST_F(DbStoreTest, DeleteItem)
{
    TestItem item;
    item.name  = "gamma";
    item.value = 5;
    item.id = store_->Insert(item);

    store_->Delete(item.id);
    EXPECT_EQ(store_->Count(), 0);
}

TEST_F(DbStoreTest, CountAndExists)
{
    TestItem a, b;
    a.name = "one"; a.value = 1;
    b.name = "two"; b.value = 2;
    store_->Insert(a);
    store_->Insert(b);

    EXPECT_EQ(store_->Count(), 2);
    EXPECT_TRUE(store_->Exists("name=?", std::string("one")));
    EXPECT_FALSE(store_->Exists("name=?", std::string("three")));
}
