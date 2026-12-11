- On Windows, a connection attempt to a loopback address where no server is listening now fails immediately in C++,
  C#, and the language mappings that use the C++ runtime. Such an attempt previously took about 2 seconds to fail.
  Windows versions older than 10.0.16299 keep the previous behavior.
