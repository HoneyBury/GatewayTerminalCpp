#include <boost_gateway/sdk/client.h>
#include <boost_gateway/sdk/version.h>

#include <iostream>

int main() {
    boost_gateway::sdk::SdkClient client;
    std::cout << "Installed Gateway SDK " << BOOST_GATEWAY_SDK_VERSION << '\n';
    return client.is_connected() ? 1 : 0;
}
