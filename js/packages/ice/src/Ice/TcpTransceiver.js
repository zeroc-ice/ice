// Copyright (c) ZeroC, Inc.

import { TCPConnectionInfo } from "./Connection.js";
import { SocketOperation } from "./SocketOperation.js";
import { Timer } from "./Timer.js";
import {
    ConnectionLostException,
    ConnectionRefusedException,
    ConnectFailedException,
    InitializationException,
    SocketException,
} from "./LocalExceptions.js";

import net from "net";

const StateNeedConnect = 0;
const StateConnectPending = 1;
const StateConnected = 2;

class TcpTransceiver {
    constructor(instance, addr, sourceAddr) {
        if (addr == null || addr.host === undefined || addr.port === undefined) {
            throw new InitializationException("invalid address provided to TcpTransceiver constructor");
        }
        this._logger = instance.logger();
        this._readBuffers = [];
        this._readPosition = 0;

        this._fd = null;
        this._addr = addr;
        this._sourceAddr = sourceAddr;
        this._desc = "local address = <not connected>\nremote address = " + addressToString(this._addr);
        this._state = StateNeedConnect;
        this._registered = false;
        this._exception = null;
    }

    setCallbacks(connectedCallback, bytesAvailableCallback, bytesWrittenCallback) {
        this._connectedCallback = connectedCallback;
        this._bytesAvailableCallback = bytesAvailableCallback;
        this._bytesWrittenCallback = bytesWrittenCallback;
    }

    //
    // Returns SocketOperation.None when initialization is complete.
    //
    initialize() {
        if (this._exception) {
            throw this._exception;
        }
        if (this._state === StateNeedConnect) {
            this._state = StateConnectPending;
            try {
                this._fd = net.createConnection({
                    port: this._addr.port,
                    host: this._addr.host,
                    localAddress: this._sourceAddr,
                });
            } catch (err) {
                this._exception = translateError(this._state, err, addressToString(this._addr));
                throw this._exception;
            }

            this._fd.on("connect", () => this.socketConnected());
            this._fd.on("data", buf => this.socketBytesAvailable(buf));

            // The error callback can be triggered from the socket write(). We don't want it to be dispatched right
            // away from within the write() so we delay the call with setImmediate. We do the same for close as a
            // precaution.
            this._fd.on("close", hadError => Timer.setImmediate(() => this.socketClosed(hadError)));
            this._fd.on("error", err => Timer.setImmediate(() => this.socketError(err)));

            return SocketOperation.Connect; // Waiting for connect to complete.
        } else if (this._state === StateConnectPending) {
            this._desc = fdToString(this._fd, this._addr);
            this._state = StateConnected;
        }

        console.assert(this._state === StateConnected);
        return SocketOperation.None;
    }

    register() {
        this._registered = true;
        this._fd.resume();
        if (this._exception) {
            this._bytesAvailableCallback();
        }
    }

    unregister() {
        if (this._fd === null) {
            console.assert(this._exception); // Socket creation failed.
            return;
        }
        this._registered = false;
        this._fd.pause();
    }

    close() {
        if (this._fd === null) {
            // Socket creation failed or the transceiver was not initialized yet. The latter happens when the
            // connection creation fails before it initializes the transceiver.
            return;
        }

        this._fd.end();
    }

    destroy() {
        if (this._fd === null) {
            // Socket creation failed or the transceiver was not initialized yet. The latter happens when the
            // connection creation fails before it initializes the transceiver.
            return;
        }
        this._fd.destroy();
        this._fd = null;
    }

    /**
     * Write the given byte buffer to the socket.
     *
     * @param byteBuffer the byte buffer to write.
     * @returns Whether or not the write operation completed synchronously.
     */
    write(byteBuffer) {
        if (this._exception) {
            throw this._exception;
        }
        console.assert(byteBuffer.remaining > 0);

        const slice = byteBuffer.b.slice(byteBuffer.position, byteBuffer.position + byteBuffer.remaining);
        let sync = true;
        sync = this._fd.write(Buffer.from(slice), null, err => {
            // A failed write is reported by the socket's error or close event, not as written bytes.
            if (!sync && !err) {
                this._bytesWrittenCallback();
            }
        });
        byteBuffer.position += byteBuffer.remaining;
        return sync;
    }

    read(byteBuffer, moreData) {
        if (this._exception) {
            throw this._exception;
        }

        moreData.value = false;

        if (this._readBuffers.length === 0) {
            return false; // No data available.
        }

        let avail = this._readBuffers[0].length - this._readPosition;
        console.assert(avail > 0);

        while (byteBuffer.remaining > 0) {
            if (avail > byteBuffer.remaining) {
                avail = byteBuffer.remaining;
            }

            this._readBuffers[0].copy(
                Buffer.from(byteBuffer.b),
                byteBuffer.position,
                this._readPosition,
                this._readPosition + avail,
            );

            byteBuffer.position += avail;
            this._readPosition += avail;
            if (this._readPosition === this._readBuffers[0].length) {
                //
                // We've exhausted the current read buffer.
                //
                this._readPosition = 0;
                this._readBuffers.shift();
                if (this._readBuffers.length === 0) {
                    break; // No more data - we're done.
                } else {
                    avail = this._readBuffers[0].length;
                }
            }
        }
        moreData.value = this._readBuffers.length > 0;

        return byteBuffer.remaining === 0;
    }

    type() {
        return "tcp";
    }

    getInfo(adapterName, connectionId) {
        console.assert(this._fd !== null);
        return new TCPConnectionInfo(
            adapterName,
            connectionId,
            this._fd.localAddress,
            this._fd.localPort,
            this._fd.remoteAddress,
            this._fd.remotePort,
        );
    }

    toString() {
        return this._desc;
    }

    socketConnected() {
        console.assert(this._connectedCallback !== null);
        this._connectedCallback();
    }

    socketBytesAvailable(buf) {
        console.assert(this._bytesAvailableCallback !== null);

        //
        // TODO: Should we set a limit on how much data we can read?
        // We can call _fd.pause() to temporarily stop reading.
        //
        if (buf.length > 0) {
            this._readBuffers.push(buf);
            this._bytesAvailableCallback();
        }
    }

    socketClosed(hadError) {
        if (hadError) {
            console.assert(this._exception !== null && this._exception !== undefined);
            return; // Already handled by the error callback.
        }

        this._exception = new ConnectionLostException(addressToString(this._addr));
        if (this._state < StateConnected) {
            this._connectedCallback();
        } else if (this._registered) {
            this._bytesAvailableCallback();
        }
    }

    socketError(err) {
        this._exception = translateError(this._state, err, addressToString(this._addr));
        if (this._state < StateConnected) {
            this._connectedCallback();
        } else if (this._registered) {
            this._bytesAvailableCallback();
        }
    }
}

function fdToString(fd, targetAddr) {
    if (fd === null) {
        return "<closed>";
    }
    return addressesToString(fd.localAddress, fd.localPort, fd.remoteAddress, fd.remotePort, targetAddr);
}

function addressToString(addr) {
    return `${addr.host}:${addr.port}`;
}

function translateError(state, err, address) {
    if (state < StateConnected) {
        if (connectionRefused(err.code)) {
            return new ConnectionRefusedException(address, { cause: err });
        } else if (connectionFailed(err.code)) {
            return new ConnectFailedException(address, { cause: err });
        }
    } else if (connectionLost(err.code)) {
        return new ConnectionLostException(address, { cause: err });
    }
    return new SocketException(`Socket error on ${address}.`, { cause: err });
}

// Combines an address and port into a host:port string, enclosing an IPv6 address in square brackets,
// e.g. [::1]:4061.
function addrToString(host, port) {
    return (host !== null && host.includes(":") ? `[${host}]` : host) + ":" + port;
}

function addressesToString(localHost, localPort, remoteHost, remotePort, targetAddr) {
    localHost = localHost === undefined ? null : localHost;
    remoteHost = remoteHost === undefined ? null : remoteHost;
    targetAddr = targetAddr === undefined ? null : targetAddr;

    const s = [];
    s.push("local address = ");
    s.push(addrToString(localHost, localPort));

    if (remoteHost === null && targetAddr !== null) {
        remoteHost = targetAddr.host;
        remotePort = targetAddr.port;
    }

    if (remoteHost === null) {
        s.push("\nremote address = <not connected>");
    } else {
        s.push("\nremote address = ");
        s.push(addrToString(remoteHost, remotePort));
    }

    return s.join("");
}

const ECONNABORTED = "ECONNABORTED";
const ECONNREFUSED = "ECONNREFUSED";
const ECONNRESET = "ECONNRESET";
const EHOSTUNREACH = "EHOSTUNREACH";
const ENETUNREACH = "ENETUNREACH";
const ENOTCONN = "ENOTCONN";
const EPIPE = "EPIPE";
const ESHUTDOWN = "ESHUTDOWN";
const ETIMEDOUT = "ETIMEDOUT";

function connectionRefused(err) {
    return err == ECONNREFUSED;
}

function connectionFailed(err) {
    return (
        err == ECONNREFUSED ||
        err == ETIMEDOUT ||
        err == ENETUNREACH ||
        err == EHOSTUNREACH ||
        err == ECONNRESET ||
        err == ESHUTDOWN ||
        err == ECONNABORTED
    );
}

function connectionLost(err) {
    return err == ECONNRESET || err == ENOTCONN || err == ESHUTDOWN || err == ECONNABORTED || err == EPIPE;
}

export { TcpTransceiver };
