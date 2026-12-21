- Fixed a bug where the invocation timeout did not apply to an `ice_invoke` or `ice_invokeAsync` request that was sent
  and waiting for its reply. Such an invocation now fails with `InvocationTimeoutException` when the timeout expires,
  like other invocations.
