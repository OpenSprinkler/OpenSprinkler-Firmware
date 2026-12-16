#include <assert.h>
#include <stddef.h>
#include "services/smtp.h"

int main(int argc, char **argv) {
	assert(argc == 2);
	struct smtp *client = NULL;
	assert(smtp_open("127.0.0.1", argv[1], SMTP_SECURITY_STARTTLS,
		SMTP_NO_CERT_VERIFY, NULL, &client) == SMTP_STATUS_OK);
	assert(smtp_auth(client, SMTP_AUTH_PLAIN, "test", "demo") == SMTP_STATUS_OK);
	assert(smtp_address_add(client, SMTP_ADDRESS_FROM, "test@example.invalid", "Demo") == SMTP_STATUS_OK);
	assert(smtp_address_add(client, SMTP_ADDRESS_TO, "local@example.invalid", "Test") == SMTP_STATUS_OK);
	assert(smtp_mail(client, "test message") == SMTP_STATUS_OK);
	assert(smtp_close(client) == SMTP_STATUS_OK);
}
