- Fixed a bug in the unmarshaling of class instances in PHP, Python and Ruby: receiving an instance of a class that
  the application's generated code declares without having loaded its definition crashed a PHP or Python application,
  and made the invocation fail in Ruby. Such a class is now treated like any other class unknown to the application.
