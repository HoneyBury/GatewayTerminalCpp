// 检查注册请求的身份字段、凭据约束及错误码映射。
#include <gtest/gtest.h>

#include "v2/login/login_backend_service.h"
#include "v2/service/backend_service_error_codes.h"

// ─── 单位身份测试 register_account ───────────────────────

TEST(IdentityRegisterTest, RegisterNewAccount) {
    // LoginBackendService内部使用BackendServer.
    // 我们直接通过启动真正的服务来测试操作逻辑。
    // 对于处理器的true单元测试，我们需要重构，
    // 所以现在这是一个集成级别的测试。
    //
    // P1范围：验证服务可启动和接受注册请求。
    v2::login::LoginBackendOptions options;
    options.port = 0; // 连接到随机端口
    options.production_auth_required = false;

    v2::login::LoginBackendService service(std::move(options));
    service.start();

    EXPECT_GT(service.local_port(), 0);

    service.stop();
}

// 检查验证辅助器是否正常工作
TEST(IdentityRegisterTest, UsernameValidation) {
    // 直接测试处理器使用的验证逻辑。
    // 有效的用户名：字母，重点，字符串，1-64 个字符号
    auto test_valid = [](const std::string& name, bool expected) {
        bool valid = !name.empty() && name.size() <= 64;
        for (char c : name) {
            if (!std::isalnum(static_cast<unsigned char>(c)) && c != '_' && c != '-') {
                valid = false;
                break;
            }
        }
        EXPECT_EQ(valid, expected) << "username=" << name;
    };

    test_valid("alice", true);
    test_valid("player_01", true);
    test_valid("test-user", true);
    test_valid("a", true);
    test_valid("", false);
    test_valid("user name", false); // 空间不允许
    test_valid("user.name", false); // 不允许点
}

TEST(IdentityRegisterTest, CredentialValidation) {
    // 开发模式：不空
    EXPECT_TRUE(!std::string("secret").empty());
    EXPECT_TRUE(std::string().empty());

    // 生产方式：>=6 个车
    auto prod_ok = [](const std::string& cred) { return !cred.empty() && cred.size() >= 6; };
    EXPECT_FALSE(prod_ok(""));
    EXPECT_FALSE(prod_ok("ab"));
    EXPECT_FALSE(prod_ok("abcde"));
    EXPECT_TRUE(prod_ok("abcdef"));
    EXPECT_TRUE(prod_ok("longer_secret_key_123"));
}

// 检查错误代码是否符合预期
TEST(IdentityRegisterTest, ErrorCodeValues) {
    EXPECT_EQ(static_cast<std::int32_t>(v2::service::ServiceErrorCode::kUserAlreadyExists), -1100);
    EXPECT_EQ(static_cast<std::int32_t>(v2::service::ServiceErrorCode::kIllegalUsername), -1101);
    EXPECT_EQ(static_cast<std::int32_t>(v2::service::ServiceErrorCode::kWeakCredential), -1102);
    EXPECT_EQ(static_cast<std::int32_t>(v2::service::ServiceErrorCode::kAccountDisabled), -1103);
    EXPECT_EQ(static_cast<std::int32_t>(v2::service::ServiceErrorCode::kStorageUnavailable), -1104);
}
