// Copyright (c) ZeroC, Inc.

// Default to OpenSSL 3.0.0 compatibility (decimal mmnnpp format)
// Hide deprecated APIs unless the user explicitly wants them
#define OPENSSL_API_COMPAT 30000
#define OPENSSL_NO_DEPRECATED

#include "../../src/Ice/SSL/SecureTransportUtil.h"
#include "Ice/SSL/ClientAuthenticationOptions.h"
#include "Ice/SSL/ServerAuthenticationOptions.h"
#include "Test.h"
#include "TestHelper.h"
#include "TestI.h"

#include <algorithm>
#include <atomic>
#include <memory>
#include <optional>
#include <string>

using namespace std;
using namespace Ice;
using namespace Ice::SSL;
using namespace Test;

#ifdef ICE_USE_OPENSSL

#    include <openssl/x509v3.h>

const string password = "password"; // NOLINT(cert-err58-cpp)

extern "C"
{
    int passwordCallback(char* buf, int size, int, void*)
    {
        size = std::min(size, static_cast<int>(password.size()));
        strncpy(buf, password.c_str(), size);
        buf[size - 1] = '\0';
        return size;
    }
}

Ice::CommunicatorPtr
createServer(ServerAuthenticationOptions serverAuthenticationOptions, TestHelper* helper)
{
    auto properties = Ice::createProperties();
    // Disable IPv6 for compatibility with Docker containers running on macOS.
    properties->setProperty("Ice.IPv6", "0");
    Ice::InitializationData initData{.properties = properties};
    Ice::CommunicatorPtr communicator = initialize(initData);
    ObjectAdapterPtr adapter = communicator->createObjectAdapterWithEndpoints(
        "ServerAdapter",
        helper->getTestEndpoint(20, "ssl"),
        serverAuthenticationOptions);
    auto obj = adapter->add<ServerPrx>(make_shared<ServerI>(communicator), Identity{.name = "server", .category = ""});
    adapter->activate();
    return communicator;
}

Ice::CommunicatorPtr
createClient(const optional<ClientAuthenticationOptions>& clientAuthenticationOptions)
{
    auto properties = Ice::createProperties();
    // Disable IPv6 for compatibility with Docker containers running on macOS.
    properties->setProperty("Ice.IPv6", "0");
    Ice::InitializationData initData{
        .properties = properties,
        .clientAuthenticationOptions = clientAuthenticationOptions.value_or(ClientAuthenticationOptions{})};
    if (IceInternal::isMinBuild())
    {
        initData.pluginFactories = {Ice::wsPluginFactory()};
    }
    return initialize(initData);
}

void
clientValidatesServerUsingCAFile(Test::TestHelper* helper, const string& testDir)
{
    cout << "client validates server certificate using a CAFile... " << flush;
    const string serverCertFile = testDir + "/ca1/server_cert.pem";
    const string serverKeyFile = testDir + "/ca1/server_key.pem";
    SSL_CTX* serverSSLContext = SSL_CTX_new(TLS_method());
    SSL_CTX_use_certificate_chain_file(serverSSLContext, serverCertFile.c_str());
    SSL_CTX_use_PrivateKey_file(serverSSLContext, serverKeyFile.c_str(), SSL_FILETYPE_PEM);
    SSL_CTX_set_default_passwd_cb(serverSSLContext, passwordCallback);

    const string clientCAFile = testDir + "/ca1/ca1_cert.pem";
    SSL_CTX* clientSSLContext = SSL_CTX_new(TLS_method());
    SSL_CTX_load_verify_file(clientSSLContext, clientCAFile.c_str());

    try
    {
        Ice::SSL::ServerAuthenticationOptions serverAuthenticationOptions{
            .serverSSLContextSelectionCallback = [serverSSLContext](const string&)
            {
                SSL_CTX_up_ref(serverSSLContext);
                return serverSSLContext;
            }};
        Ice::CommunicatorHolder serverCommunicator(createServer(serverAuthenticationOptions, helper));

        Ice::SSL::ClientAuthenticationOptions clientAuthenticationOptions{
            .clientSSLContextSelectionCallback = [clientSSLContext](const string&)
            {
                SSL_CTX_up_ref(clientSSLContext);
                return clientSSLContext;
            }};
        Ice::CommunicatorHolder clientCommunicator(createClient(clientAuthenticationOptions));

        ServerPrx obj(clientCommunicator.communicator(), "server:" + helper->getTestEndpoint(20, "ssl"));
        obj->ice_ping();
    }
    catch (...)
    {
        SSL_CTX_free(serverSSLContext);
        SSL_CTX_free(clientSSLContext);
        throw;
    }
    SSL_CTX_free(serverSSLContext);
    SSL_CTX_free(clientSSLContext);
    cout << "ok" << endl;
}

void
clientValidatesServerUsingValidationCallback(Test::TestHelper* helper, const string& testDir)
{
    cout << "client validates server certificate using validation callback... " << flush;

    const string serverCertFile = testDir + "/ca1/server_cert.pem";
    const string serverKeyFile = testDir + "/ca1/server_key.pem";
    SSL_CTX* serverSSLContext = SSL_CTX_new(TLS_server_method());
    SSL_CTX_use_certificate_chain_file(serverSSLContext, serverCertFile.c_str());
    SSL_CTX_use_PrivateKey_file(serverSSLContext, serverKeyFile.c_str(), SSL_FILETYPE_PEM);
    SSL_CTX_set_default_passwd_cb(serverSSLContext, passwordCallback);

    // The server certificate is not trusted by the client CA, but the validation callback accepts the server
    // certificate.
    const string clientCAFile = testDir + "/ca2/ca2_cert.pem";
    SSL_CTX* clientSSLContext = SSL_CTX_new(TLS_client_method());
    SSL_CTX_load_verify_file(clientSSLContext, clientCAFile.c_str());

    try
    {
        Ice::SSL::ServerAuthenticationOptions serverAuthenticationOptions{
            .serverSSLContextSelectionCallback = [serverSSLContext](const string&)
            {
                SSL_CTX_up_ref(serverSSLContext);
                return serverSSLContext;
            }};
        Ice::CommunicatorHolder serverCommunicator(createServer(serverAuthenticationOptions, helper));

        Ice::SSL::ClientAuthenticationOptions clientAuthenticationOptions{
            .clientSSLContextSelectionCallback =
                [clientSSLContext](const string&)
            {
                SSL_CTX_up_ref(clientSSLContext);
                return clientSSLContext;
            },
            .serverCertificateValidationCallback = [](bool, X509_STORE_CTX*, const Ice::SSL::ConnectionInfoPtr&)
            { return true; }};
        Ice::CommunicatorHolder clientCommunicator(createClient(clientAuthenticationOptions));
        ServerPrx obj(clientCommunicator.communicator(), "server:" + helper->getTestEndpoint(20, "ssl"));
        obj->ice_ping();
    }
    catch (...)
    {
        SSL_CTX_free(serverSSLContext);
        SSL_CTX_free(clientSSLContext);
        throw;
    }
    SSL_CTX_free(serverSSLContext);
    SSL_CTX_free(clientSSLContext);
    cout << "ok" << endl;
}

void
clientRejectsServerUsingCAFile(Test::TestHelper* helper, const string& testDir)
{
    cout << "client rejects server certificate using a CAFile... " << flush;

    const string serverCertFile = testDir + "/ca1/server_cert.pem";
    const string serverKeyFile = testDir + "/ca1/server_key.pem";
    SSL_CTX* serverSSLContext = SSL_CTX_new(TLS_server_method());
    SSL_CTX_use_certificate_chain_file(serverSSLContext, serverCertFile.c_str());
    SSL_CTX_use_PrivateKey_file(serverSSLContext, serverKeyFile.c_str(), SSL_FILETYPE_PEM);
    SSL_CTX_set_default_passwd_cb(serverSSLContext, passwordCallback);

    // The CAs used by the client don't trust the server certificate.
    const string clientCAFile = testDir + "/ca2/ca2_cert.pem";
    SSL_CTX* clientSSLContext = SSL_CTX_new(TLS_client_method());
    SSL_CTX_load_verify_file(clientSSLContext, clientCAFile.c_str());

    try
    {
        Ice::SSL::ServerAuthenticationOptions serverAuthenticationOptions{
            .serverSSLContextSelectionCallback = [serverSSLContext](const string&)
            {
                SSL_CTX_up_ref(serverSSLContext);
                return serverSSLContext;
            }};
        Ice::CommunicatorHolder serverCommunicator(createServer(serverAuthenticationOptions, helper));

        Ice::SSL::ClientAuthenticationOptions clientAuthenticationOptions{
            .clientSSLContextSelectionCallback = [clientSSLContext](const string&)
            {
                SSL_CTX_up_ref(clientSSLContext);
                return clientSSLContext;
            }};
        Ice::CommunicatorHolder clientCommunicator(createClient(clientAuthenticationOptions));
        ServerPrx obj(clientCommunicator.communicator(), "server:" + helper->getTestEndpoint(20, "ssl"));
        try
        {
            obj->ice_ping();
            test(false);
        }
        catch (const Ice::SecurityException&)
        {
            // Expected
        }
    }
    catch (...)
    {
        SSL_CTX_free(serverSSLContext);
        SSL_CTX_free(clientSSLContext);
        throw;
    }
    SSL_CTX_free(serverSSLContext);
    SSL_CTX_free(clientSSLContext);
    cout << "ok" << endl;
}

void
clientRejectsServerUsingDefaultSettings(Test::TestHelper* helper, const string& testDir)
{
    cout << "client rejects server certificate using the default settings... " << flush;
    const string serverCertFile = testDir + "/ca1/server_cert.pem";
    const string serverKeyFile = testDir + "/ca1/server_key.pem";
    SSL_CTX* serverSSLContext = SSL_CTX_new(TLS_server_method());
    SSL_CTX_use_certificate_chain_file(serverSSLContext, serverCertFile.c_str());
    SSL_CTX_use_PrivateKey_file(serverSSLContext, serverKeyFile.c_str(), SSL_FILETYPE_PEM);
    SSL_CTX_set_default_passwd_cb(serverSSLContext, passwordCallback);

    try
    {
        Ice::SSL::ServerAuthenticationOptions serverAuthenticationOptions{
            .serverSSLContextSelectionCallback = [serverSSLContext](const string&)
            {
                SSL_CTX_up_ref(serverSSLContext);
                return serverSSLContext;
            }};
        Ice::CommunicatorHolder serverCommunicator(createServer(serverAuthenticationOptions, helper));

        // The client doesn't provide SSL authentication options. The system OpenSSL configuration would be used. The
        // system configuration doesn't trust the server certificate CA, and the certificate should be rejected.
        Ice::CommunicatorHolder clientCommunicator(createClient(nullopt));

        ServerPrx obj(clientCommunicator.communicator(), "server:" + helper->getTestEndpoint(20, "ssl"));
        try
        {
            obj->ice_ping();
            test(false);
        }
        catch (const Ice::SecurityException&)
        {
            // Expected
        }
    }
    catch (...)
    {
        SSL_CTX_free(serverSSLContext);
        throw;
    }
    SSL_CTX_free(serverSSLContext);
    cout << "ok" << endl;
}

void
clientRejectsServerUsingValidationCallback(Test::TestHelper* helper, const string& testDir)
{
    cout << "client rejects server certificate using a validation callback... " << flush;
    const string serverCertFile = testDir + "/ca1/server_cert.pem";
    const string serverKeyFile = testDir + "/ca1/server_key.pem";
    SSL_CTX* serverSSLContext = SSL_CTX_new(TLS_method());
    SSL_CTX_use_certificate_chain_file(serverSSLContext, serverCertFile.c_str());
    SSL_CTX_use_PrivateKey_file(serverSSLContext, serverKeyFile.c_str(), SSL_FILETYPE_PEM);
    SSL_CTX_set_default_passwd_cb(serverSSLContext, passwordCallback);

    // The client trusted root certificates include the server certificate CA, but the validation callback
    // rejects the server certificate.
    const string clientCAFile = testDir + "/ca1/ca1_cert.pem";
    SSL_CTX* clientSSLContext = SSL_CTX_new(TLS_method());
    SSL_CTX_load_verify_file(clientSSLContext, clientCAFile.c_str());

    try
    {
        Ice::SSL::ServerAuthenticationOptions serverAuthenticationOptions{
            .serverSSLContextSelectionCallback = [serverSSLContext](const string&)
            {
                SSL_CTX_up_ref(serverSSLContext);
                return serverSSLContext;
            }};
        Ice::CommunicatorHolder serverCommunicator(createServer(serverAuthenticationOptions, helper));

        Ice::SSL::ClientAuthenticationOptions clientAuthenticationOptions{
            .clientSSLContextSelectionCallback =
                [clientSSLContext](const string&)
            {
                SSL_CTX_up_ref(clientSSLContext);
                return clientSSLContext;
            },
            .serverCertificateValidationCallback = [](bool, X509_STORE_CTX*, const Ice::SSL::ConnectionInfoPtr&)
            { return false; }};
        Ice::CommunicatorHolder clientCommunicator(createClient(clientAuthenticationOptions));

        ServerPrx obj(clientCommunicator.communicator(), "server:" + helper->getTestEndpoint(20, "ssl"));
        try
        {
            obj->ice_ping();
            test(false);
        }
        catch (const Ice::SecurityException&)
        {
            // Expected
        }
    }
    catch (...)
    {
        SSL_CTX_free(serverSSLContext);
        SSL_CTX_free(clientSSLContext);
        throw;
    }
    SSL_CTX_free(serverSSLContext);
    SSL_CTX_free(clientSSLContext);
    cout << "ok" << endl;
}

void
serverValidatesClientUsingCAFile(Test::TestHelper* helper, const string& testDir)
{
    cout << "server validates client certificate using a CAFile... " << flush;

    // The CA used by the server trusts the client certificate.
    const string serverCertFile = testDir + "/ca1/server_cert.pem";
    const string serverKeyFile = testDir + "/ca1/server_key.pem";
    const string serverCAFile = testDir + "/ca1/ca1_cert.pem";
    SSL_CTX* serverSSLContext = SSL_CTX_new(TLS_method());
    SSL_CTX_use_certificate_chain_file(serverSSLContext, serverCertFile.c_str());
    SSL_CTX_use_PrivateKey_file(serverSSLContext, serverKeyFile.c_str(), SSL_FILETYPE_PEM);
    SSL_CTX_set_default_passwd_cb(serverSSLContext, passwordCallback);
    SSL_CTX_load_verify_file(serverSSLContext, serverCAFile.c_str());

    const string clientCertFile = testDir + "/ca1/client_cert.pem";
    const string clientKeyFile = testDir + "/ca1/client_key.pem";
    const string clientCAFile = testDir + "/ca1/ca1_cert.pem";
    SSL_CTX* clientSSLContext = SSL_CTX_new(TLS_method());
    SSL_CTX_use_certificate_chain_file(clientSSLContext, clientCertFile.c_str());
    SSL_CTX_use_PrivateKey_file(clientSSLContext, clientKeyFile.c_str(), SSL_FILETYPE_PEM);
    SSL_CTX_set_default_passwd_cb(clientSSLContext, passwordCallback);
    SSL_CTX_load_verify_file(clientSSLContext, clientCAFile.c_str());

    try
    {
        Ice::SSL::ServerAuthenticationOptions serverAuthenticationOptions{
            .serverSSLContextSelectionCallback =
                [serverSSLContext](const string&)
            {
                SSL_CTX_up_ref(serverSSLContext);
                return serverSSLContext;
            },
            // Ensure that the client provides a certificate
            .sslNewSessionCallback = [](::SSL* ssl, const string&)
            { SSL_set_verify(ssl, SSL_VERIFY_PEER | SSL_VERIFY_FAIL_IF_NO_PEER_CERT, nullptr); }};
        Ice::CommunicatorHolder serverCommunicator(createServer(serverAuthenticationOptions, helper));

        Ice::SSL::ClientAuthenticationOptions clientAuthenticationOptions{
            .clientSSLContextSelectionCallback = [clientSSLContext](const string&)
            {
                SSL_CTX_up_ref(clientSSLContext);
                return clientSSLContext;
            }};
        Ice::CommunicatorHolder clientCommunicator(createClient(clientAuthenticationOptions));

        ServerPrx obj(clientCommunicator.communicator(), "server:" + helper->getTestEndpoint(20, "ssl"));
        obj->ice_ping();
    }
    catch (...)
    {
        SSL_CTX_free(serverSSLContext);
        SSL_CTX_free(clientSSLContext);
        throw;
    }
    SSL_CTX_free(serverSSLContext);
    SSL_CTX_free(clientSSLContext);
    cout << "ok" << endl;
}

void
serverValidatesClientUsingValidationCallback(Test::TestHelper* helper, const string& testDir)
{
    cout << "server validates client certificate using validation callback... " << flush;

    // The client certificate is not trusted by the server CA, but the validation callback accepts the client
    // certificate.
    const string serverCertFile = testDir + "/ca1/server_cert.pem";
    const string serverKeyFile = testDir + "/ca1/server_key.pem";
    const string serverCAFile = testDir + "/ca2/ca2_cert.pem";
    SSL_CTX* serverSSLContext = SSL_CTX_new(TLS_method());
    SSL_CTX_use_certificate_chain_file(serverSSLContext, serverCertFile.c_str());
    SSL_CTX_use_PrivateKey_file(serverSSLContext, serverKeyFile.c_str(), SSL_FILETYPE_PEM);
    SSL_CTX_set_default_passwd_cb(serverSSLContext, passwordCallback);
    SSL_CTX_load_verify_file(serverSSLContext, serverCAFile.c_str());

    const string clientCertFile = testDir + "/ca1/client_cert.pem";
    const string clientKeyFile = testDir + "/ca1/client_key.pem";
    const string clientCAFile = testDir + "/ca1/ca1_cert.pem";
    SSL_CTX* clientSSLContext = SSL_CTX_new(TLS_method());
    SSL_CTX_use_certificate_chain_file(clientSSLContext, clientCertFile.c_str());
    SSL_CTX_use_PrivateKey_file(clientSSLContext, clientKeyFile.c_str(), SSL_FILETYPE_PEM);
    SSL_CTX_set_default_passwd_cb(clientSSLContext, passwordCallback);
    SSL_CTX_load_verify_file(clientSSLContext, clientCAFile.c_str());

    try
    {
        Ice::SSL::ServerAuthenticationOptions serverAuthenticationOptions{
            .serverSSLContextSelectionCallback =
                [serverSSLContext](const string&)
            {
                SSL_CTX_up_ref(serverSSLContext);
                return serverSSLContext;
            },
            // Ensure that the client provides a certificate
            .sslNewSessionCallback = [](::SSL* ssl, const string&)
            { SSL_set_verify(ssl, SSL_VERIFY_PEER | SSL_VERIFY_FAIL_IF_NO_PEER_CERT, nullptr); },
            .clientCertificateValidationCallback = [](bool, X509_STORE_CTX*, const Ice::SSL::ConnectionInfoPtr&)
            { return true; }};
        Ice::CommunicatorHolder serverCommunicator(createServer(serverAuthenticationOptions, helper));

        Ice::SSL::ClientAuthenticationOptions clientAuthenticationOptions{
            .clientSSLContextSelectionCallback = [clientSSLContext](const string&)
            {
                SSL_CTX_up_ref(clientSSLContext);
                return clientSSLContext;
            }};
        Ice::CommunicatorHolder clientCommunicator(createClient(clientAuthenticationOptions));

        ServerPrx obj(clientCommunicator.communicator(), "server:" + helper->getTestEndpoint(20, "ssl"));
        obj->ice_ping();
    }
    catch (...)
    {
        SSL_CTX_free(serverSSLContext);
        SSL_CTX_free(clientSSLContext);
        throw;
    }
    SSL_CTX_free(serverSSLContext);
    SSL_CTX_free(clientSSLContext);
    cout << "ok" << endl;
}

void
serverRejectsClientUsingCAFile(Test::TestHelper* helper, const string& testDir)
{
    cout << "server rejects client certificate using a CAFile... " << flush;

    // The CAs used by the server don't trust the certificate used by the client.
    const string serverCertFile = testDir + "/ca1/server_cert.pem";
    const string serverKeyFile = testDir + "/ca1/server_key.pem";
    const string serverCAFile = testDir + "/ca2/ca2_cert.pem";
    SSL_CTX* serverSSLContext = SSL_CTX_new(TLS_method());
    SSL_CTX_use_certificate_chain_file(serverSSLContext, serverCertFile.c_str());
    SSL_CTX_use_PrivateKey_file(serverSSLContext, serverKeyFile.c_str(), SSL_FILETYPE_PEM);
    SSL_CTX_set_default_passwd_cb(serverSSLContext, passwordCallback);
    SSL_CTX_load_verify_file(serverSSLContext, serverCAFile.c_str());

    const string clientCertFile = testDir + "/ca1/client_cert.pem";
    const string clientKeyFile = testDir + "/ca1/client_key.pem";
    const string clientCAFile = testDir + "/ca1/ca1_cert.pem";
    SSL_CTX* clientSSLContext = SSL_CTX_new(TLS_method());
    SSL_CTX_use_certificate_chain_file(clientSSLContext, clientCertFile.c_str());
    SSL_CTX_use_PrivateKey_file(clientSSLContext, clientKeyFile.c_str(), SSL_FILETYPE_PEM);
    SSL_CTX_set_default_passwd_cb(clientSSLContext, passwordCallback);
    SSL_CTX_load_verify_file(clientSSLContext, clientCAFile.c_str());

    try
    {
        Ice::SSL::ServerAuthenticationOptions serverAuthenticationOptions{
            .serverSSLContextSelectionCallback =
                [serverSSLContext](const string&)
            {
                SSL_CTX_up_ref(serverSSLContext);
                return serverSSLContext;
            },
            // Ensure that the client provides a certificate
            .sslNewSessionCallback = [](::SSL* ssl, const string&)
            { SSL_set_verify(ssl, SSL_VERIFY_PEER | SSL_VERIFY_FAIL_IF_NO_PEER_CERT, nullptr); }};
        Ice::CommunicatorHolder serverCommunicator(createServer(serverAuthenticationOptions, helper));

        Ice::SSL::ClientAuthenticationOptions clientAuthenticationOptions{
            .clientSSLContextSelectionCallback = [clientSSLContext](const string&)
            {
                SSL_CTX_up_ref(clientSSLContext);
                return clientSSLContext;
            }};
        Ice::CommunicatorHolder clientCommunicator(createClient(clientAuthenticationOptions));

        ServerPrx obj(clientCommunicator.communicator(), "server:" + helper->getTestEndpoint(20, "ssl"));
        try
        {
            obj->ice_ping();
            test(false);
        }
        catch (const Ice::ConnectionLostException&)
        {
            // Expected
        }
    }
    catch (...)
    {
        SSL_CTX_free(serverSSLContext);
        SSL_CTX_free(clientSSLContext);
        throw;
    }
    SSL_CTX_free(serverSSLContext);
    SSL_CTX_free(clientSSLContext);
    cout << "ok" << endl;
}

void
serverRejectsClientUsingDefaultSettings(Test::TestHelper* helper, const string& testDir)
{
    cout << "server rejects client certificate using the default settings... " << flush;

    // The server doesn't configure any CAs, the system OpenSSL configuration would be used. The
    // system CAs don't trust the client certificate and the connection should be rejected.
    const string serverCertFile = testDir + "/ca1/server_cert.pem";
    const string serverKeyFile = testDir + "/ca1/server_key.pem";
    SSL_CTX* serverSSLContext = SSL_CTX_new(TLS_method());
    SSL_CTX_use_certificate_chain_file(serverSSLContext, serverCertFile.c_str());
    SSL_CTX_use_PrivateKey_file(serverSSLContext, serverKeyFile.c_str(), SSL_FILETYPE_PEM);
    SSL_CTX_set_default_passwd_cb(serverSSLContext, passwordCallback);

    const string clientCertFile = testDir + "/ca1/client_cert.pem";
    const string clientKeyFile = testDir + "/ca1/client_key.pem";
    const string clientCAFile = testDir + "/ca1/ca1_cert.pem";
    SSL_CTX* clientSSLContext = SSL_CTX_new(TLS_method());
    SSL_CTX_use_certificate_chain_file(clientSSLContext, clientCertFile.c_str());
    SSL_CTX_use_PrivateKey_file(clientSSLContext, clientKeyFile.c_str(), SSL_FILETYPE_PEM);
    SSL_CTX_set_default_passwd_cb(clientSSLContext, passwordCallback);
    SSL_CTX_load_verify_file(clientSSLContext, clientCAFile.c_str());

    try
    {
        Ice::SSL::ServerAuthenticationOptions serverAuthenticationOptions{
            .serverSSLContextSelectionCallback =
                [serverSSLContext](const string&)
            {
                SSL_CTX_up_ref(serverSSLContext);
                return serverSSLContext;
            },
            .sslNewSessionCallback = [](::SSL* ssl, const string&)
            { SSL_set_verify(ssl, SSL_VERIFY_PEER | SSL_VERIFY_FAIL_IF_NO_PEER_CERT, nullptr); }};
        Ice::CommunicatorHolder serverCommunicator(createServer(serverAuthenticationOptions, helper));

        Ice::SSL::ClientAuthenticationOptions clientAuthenticationOptions{
            .clientSSLContextSelectionCallback = [clientSSLContext](const string&)
            {
                SSL_CTX_up_ref(clientSSLContext);
                return clientSSLContext;
            }};
        Ice::CommunicatorHolder clientCommunicator(createClient(clientAuthenticationOptions));

        ServerPrx obj(clientCommunicator.communicator(), "server:" + helper->getTestEndpoint(20, "ssl"));
        try
        {
            obj->ice_ping();
            test(false);
        }
        catch (const Ice::ConnectionLostException&)
        {
            // Expected
        }
    }
    catch (...)
    {
        SSL_CTX_free(serverSSLContext);
        SSL_CTX_free(clientSSLContext);
        throw;
    }
    SSL_CTX_free(serverSSLContext);
    SSL_CTX_free(clientSSLContext);
    cout << "ok" << endl;
}

void
serverRejectsClientUsingValidationCallback(Test::TestHelper* helper, const string& testDir)
{
    cout << "server reject client certificate using a validation callback... " << flush;
    SSL_CTX* serverSSLContext = SSL_CTX_new(TLS_method());

    // The server configured CAs trust the client certificate, but the installed validation callback explicitly
    // rejects the client certificate.
    const string serverCertFile = testDir + "/ca1/server_cert.pem";
    const string serverKeyFile = testDir + "/ca1/server_key.pem";
    const string serverCAFile = testDir + "/ca1/ca1_cert.pem";
    SSL_CTX_use_certificate_chain_file(serverSSLContext, serverCertFile.c_str());
    SSL_CTX_use_PrivateKey_file(serverSSLContext, serverKeyFile.c_str(), SSL_FILETYPE_PEM);
    SSL_CTX_set_default_passwd_cb(serverSSLContext, passwordCallback);
    SSL_CTX_load_verify_file(serverSSLContext, serverCAFile.c_str());

    const string clientCertFile = testDir + "/ca1/client_cert.pem";
    const string clientKeyFile = testDir + "/ca1/client_key.pem";
    const string clientCAFile = testDir + "/ca1/ca1_cert.pem";
    SSL_CTX* clientSSLContext = SSL_CTX_new(TLS_method());
    SSL_CTX_use_certificate_chain_file(clientSSLContext, clientCertFile.c_str());
    SSL_CTX_use_PrivateKey_file(clientSSLContext, clientKeyFile.c_str(), SSL_FILETYPE_PEM);
    SSL_CTX_set_default_passwd_cb(clientSSLContext, passwordCallback);
    SSL_CTX_load_verify_file(clientSSLContext, clientCAFile.c_str());

    try
    {
        Ice::SSL::ServerAuthenticationOptions serverAuthenticationOptions{
            .serverSSLContextSelectionCallback =
                [serverSSLContext](const string&)
            {
                SSL_CTX_up_ref(serverSSLContext);
                return serverSSLContext;
            },
            .sslNewSessionCallback = [](::SSL* ssl, const string&)
            { SSL_set_verify(ssl, SSL_VERIFY_PEER | SSL_VERIFY_FAIL_IF_NO_PEER_CERT, nullptr); },
            .clientCertificateValidationCallback = [](bool, X509_STORE_CTX*, const Ice::SSL::ConnectionInfoPtr&)
            { return false; }};
        Ice::CommunicatorHolder serverCommunicator(createServer(serverAuthenticationOptions, helper));

        Ice::SSL::ClientAuthenticationOptions clientAuthenticationOptions{
            .clientSSLContextSelectionCallback = [clientSSLContext](const string&)
            {
                SSL_CTX_up_ref(clientSSLContext);
                return clientSSLContext;
            }};
        Ice::CommunicatorHolder clientCommunicator(createClient(clientAuthenticationOptions));

        ServerPrx obj(clientCommunicator.communicator(), "server:" + helper->getTestEndpoint(20, "ssl"));
        try
        {
            obj->ice_ping();
            test(false);
        }
        catch (const Ice::ConnectionLostException&)
        {
            // Expected
        }
    }
    catch (...)
    {
        SSL_CTX_free(serverSSLContext);
        SSL_CTX_free(clientSSLContext);
        throw;
    }
    SSL_CTX_free(serverSSLContext);
    SSL_CTX_free(clientSSLContext);
    cout << "ok" << endl;
}

void
serverHotCertificateReload(Test::TestHelper* helper, const string& testDir)
{
    cout << "server hot certificate reload... " << flush;
    class ServerState final
    {
    public:
        ServerState(const string& serverCertFile, const string& serverKeyFile)
            : _serverSSLContext(SSL_CTX_new(TLS_method()))
        {
            SSL_CTX_use_certificate_chain_file(_serverSSLContext, serverCertFile.c_str());
            SSL_CTX_use_PrivateKey_file(_serverSSLContext, serverKeyFile.c_str(), SSL_FILETYPE_PEM);
            SSL_CTX_set_default_passwd_cb(_serverSSLContext, passwordCallback);
        }

        ~ServerState()
        {
            if (_serverSSLContext)
            {
                SSL_CTX_free(_serverSSLContext);
            }
        }

        [[nodiscard]] SSL_CTX* serverSSLContext() const { return _serverSSLContext; }

        void reloadSSLContext(const string& serverCertFile, const string& serverKeyFile)
        {
            if (_serverSSLContext)
            {
                SSL_CTX_free(_serverSSLContext);
            }
            _serverSSLContext = SSL_CTX_new(TLS_method());
            SSL_CTX_use_certificate_chain_file(_serverSSLContext, serverCertFile.c_str());
            SSL_CTX_use_PrivateKey_file(_serverSSLContext, serverKeyFile.c_str(), SSL_FILETYPE_PEM);
            SSL_CTX_set_default_passwd_cb(_serverSSLContext, passwordCallback);
        }

    private:
        SSL_CTX* _serverSSLContext = nullptr;
    };

    ServerState serverState(testDir + "/ca1/server_cert.pem", testDir + "/ca1/server_key.pem");

    const string clientCA1File = testDir + "/ca1/ca1_cert.pem";
    SSL_CTX* clientSSLContextCA1 = SSL_CTX_new(TLS_method());
    SSL_CTX_load_verify_file(clientSSLContextCA1, clientCA1File.c_str());

    const string clientCA2File = testDir + "/ca2/ca2_cert.pem";
    SSL_CTX* clientSSLContextCA2 = SSL_CTX_new(TLS_method());
    SSL_CTX_load_verify_file(clientSSLContextCA2, clientCA2File.c_str());

    try
    {
        Ice::SSL::ServerAuthenticationOptions serverAuthenticationOptions{
            .serverSSLContextSelectionCallback = [&serverState](const string&)
            {
                SSL_CTX* serverSSLContext = serverState.serverSSLContext();
                SSL_CTX_up_ref(serverSSLContext);
                return serverSSLContext;
            }};
        Ice::CommunicatorHolder serverCommunicator(createServer(serverAuthenticationOptions, helper));

        {
            Ice::SSL::ClientAuthenticationOptions clientAuthenticationOptions{
                .clientSSLContextSelectionCallback = [clientSSLContextCA1](const string&)
                {
                    SSL_CTX_up_ref(clientSSLContextCA1);
                    return clientSSLContextCA1;
                }};
            Ice::CommunicatorHolder clientCommunicator(createClient(clientAuthenticationOptions));

            ServerPrx obj(clientCommunicator.communicator(), "server:" + helper->getTestEndpoint(20, "ssl"));
            obj->ice_ping();
        }

        {
            // CA2 is not accepted with the initial configuration
            Ice::SSL::ClientAuthenticationOptions clientAuthenticationOptions{
                .clientSSLContextSelectionCallback = [clientSSLContextCA2](const string&)
                {
                    SSL_CTX_up_ref(clientSSLContextCA2);
                    return clientSSLContextCA2;
                }};
            Ice::CommunicatorHolder clientCommunicator(createClient(clientAuthenticationOptions));

            ServerPrx obj(clientCommunicator.communicator(), "server:" + helper->getTestEndpoint(20, "ssl"));
            try
            {
                obj->ice_ping();
                test(false);
            }
            catch (const Ice::SecurityException&)
            {
                // Expected
            }
        }

        serverState.reloadSSLContext(testDir + "/ca2/server_cert.pem", testDir + "/ca2/server_key.pem");

        {
            // CA2 is accepted with the new configuration
            Ice::SSL::ClientAuthenticationOptions clientAuthenticationOptions{
                .clientSSLContextSelectionCallback = [clientSSLContextCA2](const string&)
                {
                    SSL_CTX_up_ref(clientSSLContextCA2);
                    return clientSSLContextCA2;
                }};
            Ice::CommunicatorHolder clientCommunicator(createClient(clientAuthenticationOptions));

            ServerPrx obj(clientCommunicator.communicator(), "server:" + helper->getTestEndpoint(20, "ssl"));
            obj->ice_ping();
        }

        {
            // CA1 is not accepted after reloading configuration
            Ice::SSL::ClientAuthenticationOptions clientAuthenticationOptions{
                .clientSSLContextSelectionCallback = [clientSSLContextCA1](const string&)
                {
                    SSL_CTX_up_ref(clientSSLContextCA1);
                    return clientSSLContextCA1;
                }};
            Ice::CommunicatorHolder clientCommunicator(createClient(clientAuthenticationOptions));

            ServerPrx obj(clientCommunicator.communicator(), "server:" + helper->getTestEndpoint(20, "ssl"));
            try
            {
                obj->ice_ping();
                test(false);
            }
            catch (const Ice::SecurityException&)
            {
                // Expected
            }
        }
    }
    catch (...)
    {
        SSL_CTX_free(clientSSLContextCA1);
        SSL_CTX_free(clientSSLContextCA2);
        throw;
    }
    SSL_CTX_free(clientSSLContextCA1);
    SSL_CTX_free(clientSSLContextCA2);
    cout << "ok" << endl;
}

/// Adds an X.509 v3 extension to a certificate, or to a CRL when @p certificate is null.
/// @param issuer The certificate of the issuer, the source of the authority key identifier.
void
addExtension(X509* issuer, X509* certificate, X509_CRL* crl, int nid, const char* value)
{
    X509V3_CTX context;
    X509V3_set_ctx(&context, issuer, certificate, nullptr, crl, 0);
    X509_EXTENSION* extension = X509V3_EXT_conf_nid(nullptr, &context, nid, value);
    test(extension);
    if (certificate)
    {
        X509_add_ext(certificate, extension, -1);
    }
    else
    {
        X509_CRL_add_ext(crl, extension, -1);
    }
    X509_EXTENSION_free(extension);
}

/// Creates a certificate. The caller owns the certificate.
/// @param commonName The common name of the certificate's subject.
/// @param key The key pair of the certificate.
/// @param issuer The certificate of the issuer, or null for a self-signed certificate.
/// @param issuerKey The key pair of the issuer, or null for a self-signed certificate.
/// @param ca When true, the certificate is a CA certificate.
/// @param expired When true, the certificate expired one hour ago. Otherwise, it expires in one hour.
X509*
createCertificate(const char* commonName, EVP_PKEY* key, X509* issuer, EVP_PKEY* issuerKey, bool ca, bool expired)
{
    static long serialNumber = 0;

    X509* certificate = X509_new();
    X509_set_version(certificate, X509_VERSION_3);
    ASN1_INTEGER* serial = ASN1_INTEGER_new();
    ASN1_INTEGER_set(serial, ++serialNumber);
    X509_set_serialNumber(certificate, serial);
    ASN1_INTEGER_free(serial);
    X509_gmtime_adj(X509_getm_notBefore(certificate), -7200);
    X509_gmtime_adj(X509_getm_notAfter(certificate), expired ? -3600 : 3600);
    X509_NAME* subject = X509_NAME_new();
    X509_NAME_add_entry_by_txt(
        subject,
        "CN",
        MBSTRING_ASC,
        reinterpret_cast<const unsigned char*>(commonName),
        -1,
        -1,
        0);
    X509_set_subject_name(certificate, subject);
    X509_set_issuer_name(certificate, issuer ? X509_get_subject_name(issuer) : subject);
    X509_NAME_free(subject);
    X509_set_pubkey(certificate, key);

    addExtension(issuer ? issuer : certificate, certificate, nullptr, NID_subject_key_identifier, "hash");
    addExtension(issuer ? issuer : certificate, certificate, nullptr, NID_authority_key_identifier, "keyid:always");
    if (ca)
    {
        addExtension(issuer ? issuer : certificate, certificate, nullptr, NID_basic_constraints, "critical,CA:TRUE");
    }
    test(X509_sign(certificate, issuerKey ? issuerKey : key, EVP_sha256()) > 0);
    return certificate;
}

/// The SSL contexts of a server that checks the CRL of its client's CA, and of a client of this server. The caller
/// owns both contexts.
struct CRLCheckContexts
{
    SSL_CTX* server;
    SSL_CTX* client;
};

/// Creates the SSL contexts of a server and a client where the CRL of the client's CA is not signed with the key of
/// the CA certificate, but with the key of a second certificate that carries the CA's name. The client sends this
/// CRL signer certificate with its own certificate. The server enables X509_V_FLAG_EXTENDED_CRL_SUPPORT, and OpenSSL
/// validates the path of the CRL signer certificate while it verifies the client's certificate.
/// @param testDir The directory of the test certificates.
/// @param crlSignerExpired When true, the CRL signer certificate is expired and its path validation fails.
CRLCheckContexts
createCRLCheckContexts(const string& testDir, bool crlSignerExpired)
{
    const char* caName = "CRL Check CA";
    EVP_PKEY* caKey = EVP_EC_gen("P-256");
    X509* caCertificate = createCertificate(caName, caKey, nullptr, nullptr, true, false);

    EVP_PKEY* crlSignerKey = EVP_EC_gen("P-256");
    X509* crlSignerCertificate = createCertificate(caName, crlSignerKey, caCertificate, caKey, false, crlSignerExpired);

    EVP_PKEY* clientKey = EVP_EC_gen("P-256");
    X509* clientCertificate = createCertificate("CRL Check Client", clientKey, caCertificate, caKey, false, false);

    // An empty CRL: the client's certificate is not revoked.
    X509_CRL* crl = X509_CRL_new();
    X509_CRL_set_version(crl, X509_CRL_VERSION_2);
    X509_CRL_set_issuer_name(crl, X509_get_subject_name(crlSignerCertificate));
    ASN1_TIME* lastUpdate = X509_gmtime_adj(nullptr, -3600);
    ASN1_TIME* nextUpdate = X509_gmtime_adj(nullptr, 3600);
    X509_CRL_set1_lastUpdate(crl, lastUpdate);
    X509_CRL_set1_nextUpdate(crl, nextUpdate);
    ASN1_TIME_free(lastUpdate);
    ASN1_TIME_free(nextUpdate);
    addExtension(crlSignerCertificate, nullptr, crl, NID_authority_key_identifier, "keyid:always");
    test(X509_CRL_sign(crl, crlSignerKey, EVP_sha256()) > 0);

    const string serverCertFile = testDir + "/ca1/server_cert.pem";
    const string serverKeyFile = testDir + "/ca1/server_key.pem";
    SSL_CTX* serverSSLContext = SSL_CTX_new(TLS_method());
    SSL_CTX_use_certificate_chain_file(serverSSLContext, serverCertFile.c_str());
    SSL_CTX_use_PrivateKey_file(serverSSLContext, serverKeyFile.c_str(), SSL_FILETYPE_PEM);
    SSL_CTX_set_default_passwd_cb(serverSSLContext, passwordCallback);
    SSL_CTX_set_verify(serverSSLContext, SSL_VERIFY_PEER | SSL_VERIFY_FAIL_IF_NO_PEER_CERT, nullptr);
    X509_STORE* store = SSL_CTX_get_cert_store(serverSSLContext);
    X509_STORE_add_cert(store, caCertificate);
    // OpenSSL reads the extensions of a CRL when it decodes the CRL: the store needs a decoded copy to see the
    // authority key identifier.
    X509_CRL* decodedCRL = X509_CRL_dup(crl);
    X509_STORE_add_crl(store, decodedCRL);
    X509_CRL_free(decodedCRL);
    X509_STORE_set_flags(store, X509_V_FLAG_CRL_CHECK | X509_V_FLAG_EXTENDED_CRL_SUPPORT);

    const string clientCAFile = testDir + "/ca1/ca1_cert.pem";
    SSL_CTX* clientSSLContext = SSL_CTX_new(TLS_method());
    SSL_CTX_use_certificate(clientSSLContext, clientCertificate);
    SSL_CTX_use_PrivateKey(clientSSLContext, clientKey);
    SSL_CTX_add1_chain_cert(clientSSLContext, crlSignerCertificate);
    SSL_CTX_load_verify_file(clientSSLContext, clientCAFile.c_str());

    // The contexts hold their own references.
    X509_CRL_free(crl);
    X509_free(clientCertificate);
    EVP_PKEY_free(clientKey);
    X509_free(crlSignerCertificate);
    EVP_PKEY_free(crlSignerKey);
    X509_free(caCertificate);
    EVP_PKEY_free(caKey);

    return CRLCheckContexts{.server = serverSSLContext, .client = clientSSLContext};
}

void
serverValidatesClientUsingCRLSignerCertificate(Test::TestHelper* helper, const string& testDir)
{
    cout << "server validates client certificate using a CRL signed with another key of the CA... " << flush;

    auto [serverSSLContext, clientSSLContext] = createCRLCheckContexts(testDir, false);
    try
    {
        Ice::SSL::ServerAuthenticationOptions serverAuthenticationOptions{
            .serverSSLContextSelectionCallback = [serverSSLContext = serverSSLContext](const string&)
            {
                SSL_CTX_up_ref(serverSSLContext);
                return serverSSLContext;
            }};
        Ice::CommunicatorHolder serverCommunicator(createServer(serverAuthenticationOptions, helper));

        Ice::SSL::ClientAuthenticationOptions clientAuthenticationOptions{
            .clientSSLContextSelectionCallback = [clientSSLContext = clientSSLContext](const string&)
            {
                SSL_CTX_up_ref(clientSSLContext);
                return clientSSLContext;
            }};
        Ice::CommunicatorHolder clientCommunicator(createClient(clientAuthenticationOptions));

        ServerPrx obj(clientCommunicator.communicator(), "server:" + helper->getTestEndpoint(20, "ssl"));
        obj->ice_ping();
    }
    catch (...)
    {
        SSL_CTX_free(serverSSLContext);
        SSL_CTX_free(clientSSLContext);
        throw;
    }
    SSL_CTX_free(serverSSLContext);
    SSL_CTX_free(clientSSLContext);
    cout << "ok" << endl;
}

void
serverRejectsClientUsingExpiredCRLSignerCertificate(Test::TestHelper* helper, const string& testDir)
{
    cout << "server rejects client certificate using a CRL signed with an expired certificate... " << flush;

    auto [serverSSLContext, clientSSLContext] = createCRLCheckContexts(testDir, true);
    atomic<int> verificationError = X509_V_OK;
    try
    {
        Ice::SSL::ServerAuthenticationOptions serverAuthenticationOptions{
            .serverSSLContextSelectionCallback =
                [serverSSLContext = serverSSLContext](const string&)
            {
                SSL_CTX_up_ref(serverSSLContext);
                return serverSSLContext;
            },
            .clientCertificateValidationCallback =
                [&verificationError](bool verified, X509_STORE_CTX* ctx, const Ice::SSL::ConnectionInfoPtr&)
            {
                if (!verified)
                {
                    verificationError = X509_STORE_CTX_get_error(ctx);
                }
                return verified;
            }};
        Ice::CommunicatorHolder serverCommunicator(createServer(serverAuthenticationOptions, helper));

        Ice::SSL::ClientAuthenticationOptions clientAuthenticationOptions{
            .clientSSLContextSelectionCallback = [clientSSLContext = clientSSLContext](const string&)
            {
                SSL_CTX_up_ref(clientSSLContext);
                return clientSSLContext;
            }};
        Ice::CommunicatorHolder clientCommunicator(createClient(clientAuthenticationOptions));

        ServerPrx obj(clientCommunicator.communicator(), "server:" + helper->getTestEndpoint(20, "ssl"));
        try
        {
            obj->ice_ping();
            test(false);
        }
        catch (const Ice::ConnectionLostException&)
        {
            // Expected
        }
        test(verificationError == X509_V_ERR_CRL_PATH_VALIDATION_ERROR);
    }
    catch (...)
    {
        SSL_CTX_free(serverSSLContext);
        SSL_CTX_free(clientSSLContext);
        throw;
    }
    SSL_CTX_free(serverSSLContext);
    SSL_CTX_free(clientSSLContext);
    cout << "ok" << endl;
}

void
allAuthenticationOptionsTests(Test::TestHelper* helper, const string& testDir)
{
    cout << "testing with OpenSSL native APIs..." << endl;

    clientValidatesServerUsingCAFile(helper, testDir);
    clientValidatesServerUsingValidationCallback(helper, testDir);
    clientRejectsServerUsingCAFile(helper, testDir);
    clientRejectsServerUsingDefaultSettings(helper, testDir);
    clientRejectsServerUsingValidationCallback(helper, testDir);

    serverValidatesClientUsingCAFile(helper, testDir);
    serverValidatesClientUsingValidationCallback(helper, testDir);
    serverRejectsClientUsingCAFile(helper, testDir);
    serverRejectsClientUsingDefaultSettings(helper, testDir);
    serverRejectsClientUsingValidationCallback(helper, testDir);
    serverValidatesClientUsingCRLSignerCertificate(helper, testDir);
    serverRejectsClientUsingExpiredCRLSignerCertificate(helper, testDir);

    serverHotCertificateReload(helper, testDir);
}

#endif
