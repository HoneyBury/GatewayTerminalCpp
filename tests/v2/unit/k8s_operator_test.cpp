// 读取仓库中的 Helm 和 CRD 文件，验证交付模板保留约定的字段。
#include "boost_gateway/sdk/sdk_client.h"

#include <chrono>
#include <fstream>
#include <gtest/gtest.h>
#include <string>
#include <type_traits>

namespace {

#ifndef PROJECT_SOURCE_DIR
#define PROJECT_SOURCE_DIR "."
#endif

std::string path(const std::string& rel) {
    return std::string(PROJECT_SOURCE_DIR) + "/" + rel;
}

std::string read_file(const std::string& p) {
    std::ifstream f(p);
    if (!f.is_open())
        return {};
    std::string content((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    return content;
}

} // namespace

// ─── K8s Operator ────────────────────────────────────────────────────────

TEST(K8sOperatorTest, CrdExistsAndValid) {
    auto crd = read_file(path("operator/boostgateway-operator/config/crd/bases/"
                              "gateway.boost.io_boostgatewayclusters.yaml"));
    EXPECT_FALSE(crd.empty()) << "CRD file missing";
    EXPECT_NE(crd.find("CustomResourceDefinition"), std::string::npos);
    EXPECT_NE(crd.find("boostgatewayclusters.gateway.boost.io"), std::string::npos);
    EXPECT_NE(crd.find("BoostGatewayCluster"), std::string::npos);
    EXPECT_NE(crd.find("openAPIV3Schema"), std::string::npos);
    EXPECT_NE(crd.find("subresources"), std::string::npos);
}

TEST(K8sOperatorTest, HelmChartExists) {
    auto chart = read_file(path("env/k8s/helm/boost-gateway/Chart.yaml"));
    EXPECT_FALSE(chart.empty()) << "Helm Chart.yaml missing";
    EXPECT_NE(chart.find("boost-gateway"), std::string::npos);
    EXPECT_NE(chart.find("Game Server Framework"), std::string::npos);

    auto values = read_file(path("env/k8s/helm/boost-gateway/values.yaml"));
    EXPECT_FALSE(values.empty()) << "Helm values.yaml missing";
    EXPECT_NE(values.find("replicas"), std::string::npos);
    EXPECT_NE(values.find("gateway:"), std::string::npos);
    EXPECT_NE(values.find("resources:"), std::string::npos);
    EXPECT_NE(values.find("monitoring:"), std::string::npos);
}

// ─── New Operator Status Field Tests ─────────────────────────────────────

TEST(K8sOperatorTest, CrdHasDesiredReplicasInStatus) {
    auto crd = read_file(path("operator/boostgateway-operator/config/crd/bases/"
                              "gateway.boost.io_boostgatewayclusters.yaml"));
    EXPECT_NE(crd.find("desiredReplicas"), std::string::npos)
        << "CRD must define desiredReplicas in status schema";
    EXPECT_NE(crd.find("components"), std::string::npos)
        << "CRD must define components array in status schema";
}

TEST(K8sOperatorTest, CrdHasEnhancedConditions) {
    auto crd = read_file(path("operator/boostgateway-operator/config/crd/bases/"
                              "gateway.boost.io_boostgatewayclusters.yaml"));
    // CRD uses x-kubernetes-preserve-unknown-fields: true for conditions,
    // which allows reason/message without explicit schema fields.
    EXPECT_TRUE(crd.find("reason") != std::string::npos ||
                crd.find("x-kubernetes-preserve-unknown-fields") != std::string::npos)
        << "CRD conditions must include 'reason' field or use preserve-unknown-fields";
    EXPECT_TRUE(crd.find("message") != std::string::npos ||
                crd.find("x-kubernetes-preserve-unknown-fields") != std::string::npos)
        << "CRD conditions must include 'message' field or use preserve-unknown-fields";
}

// ─── SDK Multi-language ──────────────────────────────────────────────────

TEST(SdkMultiLanguageTest, CsharpSdkExists) {
    auto cs = read_file(path("sdk/csharp/SdkClient.cs"));
    EXPECT_FALSE(cs.empty()) << "C# SDK missing";
    EXPECT_NE(cs.find("class SdkClient"), std::string::npos);
    EXPECT_NE(cs.find("DllImport"), std::string::npos); // v4.1: C API via P/Invoke
    EXPECT_NE(cs.find("gsdk_create"), std::string::npos);
    EXPECT_NE(cs.find("gsdk_login"), std::string::npos);
}

TEST(SdkMultiLanguageTest, CppSdkV3Compatible) {
    using namespace boost_gateway::sdk;
    using Login = LoginResult (SdkClient::*)(const std::string&, const std::string&,
                                             std::chrono::milliseconds);
    using SendBattleInput =
        BattleInputResult (SdkClient::*)(const std::string&, std::chrono::milliseconds);

    static_assert(std::is_same_v<decltype(&SdkClient::login), Login>);
    static_assert(std::is_same_v<decltype(&SdkClient::send_battle_input), SendBattleInput>);
}

TEST(SdkMultiLanguageTest, AllSdksHaveConsistentApi) {
    auto cpp = read_file(path("sdk/include/boost_gateway/sdk/sdk_client.h"));
    auto cs = read_file(path("sdk/csharp/SdkClient.cs"));

    for (auto* sdk : {&cpp, &cs}) {
        bool has_api = sdk->find("connect") != std::string::npos ||
                       sdk->find("Connect") != std::string::npos ||
                       sdk->find("gsdk_connect") != std::string::npos;
        EXPECT_TRUE(has_api) << "SDK missing connect";
        has_api = sdk->find("login") != std::string::npos ||
                  sdk->find("Login") != std::string::npos ||
                  sdk->find("gsdk_login") != std::string::npos;
        EXPECT_TRUE(has_api) << "SDK missing login";
    }
}
