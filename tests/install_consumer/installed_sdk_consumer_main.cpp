// 以外部项目的方式包含 SDK 公共头文件并调用已安装库，验证导出链接关系。
#include <boost_gateway/sdk/sdk_client.h>
#include <boost_gateway/sdk/version.h>

#include <iostream>

int main() {
    boost_gateway::sdk::SdkClient client;
    std::cout << "Installed Gateway SDK " << BOOST_GATEWAY_SDK_VERSION << '\n';
    return client.is_connected() ? 1 : 0;
}
