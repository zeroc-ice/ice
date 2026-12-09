# Copyright (c) ZeroC, Inc.

top_srcdir := ..

include $(top_srcdir)/config/Make.rules

# Processes msbuild leaves behind after the build keep make's output open, so anything reading it hangs. /nr:false
# keeps msbuild from leaving its worker nodes, and builds shut down the C# compiler server once msbuild exits.
DOTNETARGS = /nr:false /m $(if $(filter yes,$(OPTIMIZE)),,/p:Configuration=Debug)

# Builds with msbuild, passing $1 as extra arguments, and keeps msbuild's exit status.
dotnet_build = dotnet msbuild msbuild/ice.proj $(DOTNETARGS) $1; status=$$?; \
               dotnet build-server shutdown --vbcscompiler; exit $$status

all::
	$(call dotnet_build)

tests::
	$(call dotnet_build)

srcs::
	$(call dotnet_build,/t:BuildDist)

distclean:: clean
clean::
	dotnet msbuild msbuild/ice.proj $(DOTNETARGS) /t:Clean

install::
	@echo nothing to install
