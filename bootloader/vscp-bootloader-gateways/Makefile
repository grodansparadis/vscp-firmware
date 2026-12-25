CC ?= cc
AR ?= ar
CFLAGS ?= -O2 -Wall -Wextra -Wpedantic
objects = vscp_gateway_boot.o tool_backends.o msp430_bsl.o

all: libvscpbootgateways.a

libvscpbootgateways.a: $(objects)
	$(AR) rcs $@ $^

%.o: %.c backends.h vscp_gateway_boot.h
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=c11 -c $< -o $@

.PHONY: all clean
clean:
	$(RM) $(objects) libvscpbootgateways.a
