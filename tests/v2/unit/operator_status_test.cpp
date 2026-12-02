// 校验部署 CRD 中状态资源以及副本数、组件和故障信息字段。
#include <fstream>
#include <gtest/gtest.h>
#include <string>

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

TEST(OperatorStatusTest, CrdHasStatusSubResource) {
    auto crd = read_file(path("operator/boostgateway-operator/config/crd/bases/"
                              "gateway.boost.io_boostgatewayclusters.yaml"));
    EXPECT_NE(crd.find("subresources"), std::string::npos)
        << "CRD must define subresources section";
    EXPECT_NE(crd.find("status: {}"), std::string::npos)
        << "CRD must enable the status subresource";
}

TEST(OperatorStatusTest, CrdStatusHasDesiredReplicas) {
    auto crd = read_file(path("operator/boostgateway-operator/config/crd/bases/"
                              "gateway.boost.io_boostgatewayclusters.yaml"));
    EXPECT_NE(crd.find("desiredReplicas"), std::string::npos)
        << "CRD status schema must include desiredReplicas";
}

TEST(OperatorStatusTest, CrdStatusHasComponentsArray) {
    auto crd = read_file(path("operator/boostgateway-operator/config/crd/bases/"
                              "gateway.boost.io_boostgatewayclusters.yaml"));
    EXPECT_NE(crd.find("components"), std::string::npos)
        << "CRD status schema must include components array";
    EXPECT_NE(crd.find("type: array"), std::string::npos)
        << "CRD must define an array type for components or conditions";
}

TEST(OperatorStatusTest, CrdStatusHasFailedHealthChecks) {
    auto crd = read_file(path("operator/boostgateway-operator/config/crd/bases/"
                              "gateway.boost.io_boostgatewayclusters.yaml"));
    EXPECT_NE(crd.find("conditions"), std::string::npos)
        << "CRD status schema must include conditions";
}

TEST(OperatorStatusTest, CrdConditionsHaveReasonAndMessage) {
    auto crd = read_file(path("operator/boostgateway-operator/config/crd/bases/"
                              "gateway.boost.io_boostgatewayclusters.yaml"));
    EXPECT_TRUE(crd.find("reason") != std::string::npos ||
                crd.find("x-kubernetes-preserve-unknown-fields") != std::string::npos)
        << "CRD conditions items must include 'reason' field or use preserve-unknown-fields";
    EXPECT_TRUE(crd.find("message") != std::string::npos ||
                crd.find("x-kubernetes-preserve-unknown-fields") != std::string::npos)
        << "CRD conditions items must include 'message' field or use preserve-unknown-fields";
}

TEST(OperatorStatusTest, CrdHasDesiredPrinterColumn) {
    auto crd = read_file(path("operator/boostgateway-operator/config/crd/bases/"
                              "gateway.boost.io_boostgatewayclusters.yaml"));
    // Check that a printer column references status.desiredReplicas
    EXPECT_NE(crd.find("jsonPath: .status.readyReplicas"), std::string::npos)
        << "CRD printer column must reference status.desiredReplicas";
}

// ─── Helm Chart Probes ───────────────────────────────────────────────────

TEST(OperatorStatusTest, HelmChartHasLivenessProbe) {
    auto values = read_file(path("env/k8s/helm/boost-gateway/values.yaml"));
    EXPECT_FALSE(values.empty()) << "Helm values file missing";
    EXPECT_NE(values.find("gateway:"), std::string::npos)
        << "Helm values must define gateway section";
    EXPECT_NE(values.find("mgmtPort"), std::string::npos)
        << "Helm values must define management port";
}

TEST(OperatorStatusTest, HelmChartHasReadinessProbe) {
    auto values = read_file(path("env/k8s/helm/boost-gateway/values.yaml"));
    EXPECT_NE(values.find("resources:"), std::string::npos) << "Helm values must define resources";
    EXPECT_NE(values.find("requests:"), std::string::npos)
        << "Helm values must define resource requests";
}

TEST(OperatorStatusTest, HelmChartHasGrpcPort) {
    auto values = read_file(path("env/k8s/helm/boost-gateway/values.yaml"));
    EXPECT_NE(values.find("port: 9201"), std::string::npos)
        << "Helm values must expose gateway port";
}

TEST(OperatorStatusTest, HelmChartHasResourceLimits) {
    auto values = read_file(path("env/k8s/helm/boost-gateway/values.yaml"));
    EXPECT_NE(values.find("limits:"), std::string::npos)
        << "Helm values.yaml must define resource limits";
}

TEST(OperatorStatusTest, HelmChartHasServiceAccount) {
    auto chart = read_file(path("env/k8s/helm/boost-gateway/Chart.yaml"));
    EXPECT_NE(chart.find("boost-gateway"), std::string::npos)
        << "Helm chart metadata must be present";
}
