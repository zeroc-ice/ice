// Copyright (c) ZeroC, Inc.

#ifndef ICE_SERVICE_INSTALLER_H
#define ICE_SERVICE_INSTALLER_H

#include "Ice/Ice.h"
#include <AccCtrl.h>

class IceServiceInstaller
{
public:
    static const int icegridregistry = 0;
    static const int icegridnode = 1;
    static const int glacier2router = 2;
    static const int serviceCount = 3;

    IceServiceInstaller(int, const std::string&, Ice::CommunicatorPtr);

    void install(const Ice::PropertiesPtr&);

    void uninstall();

    static std::vector<std::string> getPropertyNames();
    static std::string serviceTypeToString(int);
    static std::string serviceTypeToLowerString(int);

    static std::string getServiceInstallerPath();

private:
    void initializeSid(const std::string&);

    void grantPermissions(
        const std::string& path,
        SE_OBJECT_TYPE type = SE_FILE_OBJECT,
        bool inherit = false,
        DWORD desiredAccess = GENERIC_READ) const;
    [[nodiscard]] bool mkdir(const std::string&) const;

    void addLog(const std::string&) const;
    void removeLog(const std::string&) const;
    [[nodiscard]] std::string createLog(const std::string&) const;
    void addSource(const std::string&, const std::string&, const std::string&) const;
    [[nodiscard]] std::string removeSource(const std::string&) const;
    [[nodiscard]] std::string mangleSource(const std::string&) const;
    [[nodiscard]] std::string createSource(const std::string&, const std::string&) const;

    [[nodiscard]] std::string getIceDLLPath(const std::string&) const;

    int _serviceType;
    std::string _configFile;
    Ice::CommunicatorPtr _communicator;

    Ice::PropertiesPtr _serviceProperties;
    std::string _serviceName;

    std::string _icegridInstanceName;
    std::string _nodeName;
    std::string _glacier2InstanceName;

    SID* _sid{nullptr};
    std::vector<std::uint8_t> _sidBuffer;

    std::string _sidName;

    bool _debug{false};
};

#endif
