// Copyright (c) ZeroC, Inc.

package com.zeroc.Ice;

import java.io.IOException;
import java.io.InputStream;
import java.nio.Buffer;
import java.nio.ByteBuffer;

/**
 * Decorates a {@link ByteBuffer} to provide an {@link InputStream} over the next {@code size} bytes of this buffer.
 * We use this to unmarshal serializable Java classes from a Slice byte sequence.
 *
 * <p>Reading from this stream advances the position of the underlying buffer. The stream reports its end once
 * {@code size} bytes have been read, even when the buffer holds more data.
 */
class InputStreamWrapper extends InputStream {
    /**
     * Constructs a stream over the {@code size} bytes that follow the current position of {@code buf}.
     *
     * @param size the number of bytes this stream provides; the caller makes sure {@code buf} holds at least that
     *     many bytes
     * @param buf the buffer to read from
     */
    public InputStreamWrapper(int size, ByteBuffer buf) {
        _buf = buf;
        _end = buf.position() + size;
        _markPos = buf.position();
    }

    @Override
    public int read() throws IOException {
        return available() > 0 ? _buf.get() & 0xFF : -1;
    }

    @Override
    public int read(byte[] b) throws IOException {
        return read(b, 0, b.length);
    }

    @Override
    public int read(byte[] b, int offset, int count) throws IOException {
        if (count == 0) {
            return 0;
        }
        int available = available();
        if (available == 0) {
            return -1;
        }
        count = Math.min(count, available);
        _buf.get(b, offset, count);
        return count;
    }

    @Override
    public int available() {
        return _end - _buf.position();
    }

    @Override
    public void mark(int readlimit) {
        _markPos = _buf.position();
    }

    @Override
    public void reset() throws IOException {
        // Cast to java.nio.Buffer to avoid incompatible covariant return type used in Java 9 java.nio.ByteBuffer
        ((Buffer) _buf).position(_markPos);
    }

    @Override
    public boolean markSupported() {
        return true;
    }

    @Override
    public void close() throws IOException {}

    private final ByteBuffer _buf;
    private final int _end;
    private int _markPos;
}
