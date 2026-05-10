#include "InetAddress.h"
InetAddress::InetAddress() {}
InetAddress::InetAddress(const std::string &ip, u_int16_t port)
{
    addr_.sin_family = AF_INET;
    addr_.sin_port = htons(port);
    addr_.sin_addr.s_addr = inet_addr(ip.c_str());
}
InetAddress::InetAddress(const sockaddr_in addr) : addr_(addr) {};
InetAddress::~InetAddress() {};

const char *InetAddress::ip() const
{
    return inet_ntoa(addr_.sin_addr);
}
u_int16_t InetAddress::port() const
{
    return ntohs(addr_.sin_port);
}
const sockaddr *InetAddress::addr() const
{
    return (sockaddr *)&addr_;
}

void InetAddress::setaddr(sockaddr_in addr)
{
    addr_ = addr;
}