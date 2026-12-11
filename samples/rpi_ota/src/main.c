/*
 * Copyright (c) 2026 Igalia S.L.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <zephyr/logging/log.h>

LOG_MODULE_REGISTER(rpi_ota, CONFIG_RPI_OTA_LOG_LEVEL);

#include <zephyr/shell/shell.h>
#include <zephyr/posix/sys/socket.h>
#include <zephyr/posix/unistd.h>
#include <zephyr/posix/arpa/inet.h>
#include <zephyr/net/net_ip.h>
#include <zephyr/net/socket.h>
#include <zephyr/posix/netdb.h>
#include <zephyr/net/http/client.h>
#include <zephyr/net/tls_credentials.h>
#include <psa/crypto.h>
#include <zephyr/net/wifi_mgmt.h>

#include "ca_certificate.h"
#include "pico/rpi_connect.h"
#include "pico/rpi_connect_ota.h"

#include "pico/ffs.h"
#include "pico/flash_image.h"
#include "pico/unique_id.h"

extern char *ffs_get_string(uint8_t file_id);

/* Minimum interval between download progress reports */
#define RPI_CONNECT_OTA_DEMO_PROGRESS_INTERVAL_MS 200

static char *token;
static char *deployment_id;
static rpi_connect_ota_install_update_ctx_t *update_ctx;
static rpi_connect_event_context_t *event_ctx;
static const char *g_rpi_connect_client_id = "96BE5607-EDF9-4403-8D49-31D17A99FAF0";

K_EVENT_DEFINE(ota_event);
enum {
	OTA_EV_DEPLOYMENT_START    = BIT(0),
	OTA_EV_DEPLOYMENT_RESUME   = BIT(1),
};

/*
 * Downloads verify the artefact host's TLS certificate against the Pi
 * Connect root CA by default. Build with
 * RPI_CONNECT_OTA_DEMO_UNVERIFIED_DOWNLOAD=1 if artefacts are hosted on
 * a server that does not chain to that root: integrity then rests
 * entirely on the deployment's SHA-256 checksum.
 */
#ifndef RPI_CONNECT_OTA_DEMO_UNVERIFIED_DOWNLOAD
#define RPI_CONNECT_OTA_DEMO_UNVERIFIED_DOWNLOAD 0
#endif

/*
 * Event-stream callback: the server has assigned a new deployment to
 * this device.
 */
static void demo_deploy_callback(const char *id, __unused void *arg) {
    if (!deployment_id) {
        deployment_id = strdup(id);
	k_event_post(&ota_event, OTA_EV_DEPLOYMENT_START);
    } else {
        LOG_INF("Already processing deployment ID=%s, ignoring new deployment ID=%s\n",
               deployment_id, id);
    }
}

static int rpi_connect_ota_demo_start_event_listener(const char *token) {
	if (event_ctx) {
		return 0;
	}

	event_ctx = rpi_connect_ota_event_listen(NULL, token,
						demo_deploy_callback, NULL);
	if (!event_ctx) {
		LOG_ERR("Failed to start event listener");
		return -1;
	}
	LOG_INF("Event listener started");

	return 0;
}

/*
 * Start the firmware download for a deployment.
 */
static void handle_deployment_download(const char *token, const char *uri,
					const char *checksum)
{
	LOG_INF("Starting update");

	update_ctx = rpi_connect_ota_install_update_start(uri, checksum,
			RPI_CONNECT_OTA_DEMO_UNVERIFIED_DOWNLOAD);
	if (update_ctx != NULL) {
		LOG_INF("Update done");
	} else {
		LOG_INF("Update failed");
		rpi_connect_ota_fail_deployment(token, deployment_id, "download failed");
	}
}

static void cleanup_deployment(char *uri, char *checksum)
{
	free(uri);
	free(checksum);
	if (deployment_id != NULL) {
		free(deployment_id);
		deployment_id = NULL;
	}
}

/*
 * Finalise a finished download: report success/failure and reboot if
 * needed.
 */
static void rpi_connect_ota_demo_complete_deployment(const char *token, int rc_done,
                                                 const rpi_connect_ota_download_result_t *result)
{
    bool transient = rc_done < 0 && rpi_connect_ota_install_update_error_is_transient(update_ctx);
    rpi_connect_ota_install_update_stop(update_ctx);
    update_ctx = NULL;

    if (rc_done > 0) {
        LOG_INF("Download succeeded for deployment ID=%s (%zu bytes sha256=%s)",
               deployment_id, result->total_bytes, result->sha256_hex);
        /*
         * Success is reported only after the new image boots and signs
         * in: mark the deployment APPLYING and reboot.
         */
        rpi_connect_ota_set_deployment_status(RPI_CONNECT_OTA_DEPLOYMENT_APPLYING);
        LOG_INF("Rebooting to apply update...");
        rpi_connect_ota_try_booting_to_flash_update();
	rpi_connect_ota_complete_deployment(token, deployment_id);
        /* Only reached if the reboot did not happen. */
        rpi_connect_ota_fail_deployment(token, update_deployment_id, "failed to apply update");
    } else if (transient) {
        /*
         * Transient transport failure: keep the deployment and let the
         * resume path retry it on the next boot.
         */
        LOG_ERR("Download failed for deployment ID=%s; assuming transient error",
               deployment_id);
    } else {
        /*
	 * HTTP error or checksum mismatch: not retrievable as-is,
	 * fail it.
         */
        rpi_connect_ota_fail_deployment(token, deployment_id, "download failed");
    }

    free(deployment_id);
    deployment_id = NULL;
}

/*
 * Resume an in-progress deployment that was interrupted by a reboot.
 */
static void rpi_connect_ota_demo_resume_deployment(const char *token)
{
	char *uri = NULL;
	char *checksum = NULL;
	int ret = 0;

	ret = rpi_connect_ota_resume_deployment(token, deployment_id,
						&uri, &checksum);
	if (ret == 0) {
		handle_deployment_download(token, uri, checksum);
	}
	cleanup_deployment(uri, checksum);
}

/*
 * Accept a newly assigned deployment and begin downloading the
 * firmware.
 */
static void rpi_connect_ota_demo_start_deployment(const char *token)
{
	char *uri = NULL;
	char *checksum = NULL;
	int ret;

	ret = rpi_connect_ota_start_deployment(token, deployment_id, &uri,
						&checksum);
	LOG_DBG("rpi_connect_ota_start_deployment: %d. uri: %s, checksum: %s",
		ret, uri, checksum);
	if (ret == 0) {
		handle_deployment_download(token, uri, checksum);
	}
	cleanup_deployment(uri, checksum);
}

static int cmd_ota_start(const struct shell *shell, size_t argc, char *argv[])
{
	char serial_number[2 * PICO_UNIQUE_BOARD_ID_SIZE_BYTES + 1];
	int ret = 0;
	int64_t server_time;

	server_time = rpi_connect_update_time();
	if (server_time > 0) {
		LOG_DBG("Server time: %lld", server_time);
	} else {
		LOG_ERR("Failed to get server time");
	}

	pico_get_unique_board_id_string(serial_number, sizeof(serial_number));
	LOG_DBG("Board serial number: %s", serial_number);

	ret = rpi_connect_ota_init(g_rpi_connect_client_id, serial_number,
						"rpi_connect_ota_demo");
	if (ret != PICO_OK) {
		LOG_ERR("Failed to sign in to Pi Connect (%d)", ret);
		return ret;
	}
	token = rpi_connect_ota_get_auth_token();
	ret = rpi_connect_ota_boot_sync(token);
	if (ret != 0) {
		LOG_ERR("rpi_connect_ota_boot_sync: %d", ret);
		return ret;
	}

	/* Check for a deployment to resume and launch it */
	deployment_id = rpi_connect_ota_get_resumable_deployment_id();
	if (deployment_id != NULL) {
		k_event_post(&ota_event, OTA_EV_DEPLOYMENT_RESUME);
		return ret;
	}

	/* Check for a deployment assigned while offline and launch it */
	ret = rpi_connect_get_pending_deployment(token, &deployment_id);
	if (ret != 0) {
		LOG_ERR("Error getting pending deployments");
	} else if (deployment_id != NULL) {
		k_event_post(&ota_event, OTA_EV_DEPLOYMENT_START);
		return ret;
	}

	/*
	 * If no deployments to resume or start were found, start the
	 * event listener.
	 */
	return rpi_connect_ota_demo_start_event_listener(token);
}

SHELL_STATIC_SUBCMD_SET_CREATE(
	rpi_ota_cmds,
	SHELL_CMD_ARG(start, NULL, "RPi Connect OTA start", cmd_ota_start, 1, 1),
	SHELL_SUBCMD_SET_END);
SHELL_CMD_REGISTER(rpi_ota, &rpi_ota_cmds, "RPi Connect test commands", NULL);

#define OTA_THREAD_STACK_SIZE  8192
K_THREAD_STACK_DEFINE(ota_thread_stack, OTA_THREAD_STACK_SIZE);
static struct k_thread ota_thread;

static void process_ota(void *p1, void *p2, void *p3)
{
	ARG_UNUSED(p1);
	ARG_UNUSED(p2);
	ARG_UNUSED(p3);

	while (1) {
		if (update_ctx != NULL) {
			/* Deployment started, download ongoing */
			rpi_connect_ota_download_result_t result;
			/*
			 * Note, this waits on a semaphore (see
			 * rpi_connect_ota_download_poll()) until the
			 * download is finished or fails.
			 */
			int rc = rpi_connect_ota_install_update_poll(update_ctx,
									&result);
			if (rc != 0) {
				rpi_connect_ota_demo_complete_deployment(token,
								rc, &result);
			}
		} else {
			/* Wait for a deployment to start or resume */
			int evt = k_event_wait_safe(&ota_event,
				OTA_EV_DEPLOYMENT_START | OTA_EV_DEPLOYMENT_RESUME,
				false, K_FOREVER);
			if (evt & OTA_EV_DEPLOYMENT_RESUME) {
				LOG_INF("Resume deployment %s", deployment_id);
				rpi_connect_ota_demo_resume_deployment(token);
			} else if (evt & OTA_EV_DEPLOYMENT_START) {
				LOG_INF("Start deployment %s", deployment_id);
				rpi_connect_ota_demo_start_deployment(token);
			} else {
				LOG_ERR("Unexpected event");
			}
		}
	}
}

static struct net_mgmt_event_callback wifi_mgmt_cb;
static struct net_mgmt_event_callback net_mgmt_cb;
#define NET_EVENT_WIFI_MASK (NET_EVENT_WIFI_CONNECT_RESULT | NET_EVENT_WIFI_DISCONNECT_RESULT)

static void net_event_handler(struct net_mgmt_event_callback *cb, uint64_t mgmt_event,
			       struct net_if *iface)
{
	if (mgmt_event == NET_EVENT_IPV4_ADDR_ADD) {
		struct net_if_config *cfg = net_if_get_config(iface);
		char buf[NET_IPV4_ADDR_LEN] = {'\0'};

		LOG_INF("DHCP done. IP Address: %s",
			net_addr_ntop(NET_AF_INET,
				&cfg->ip.ipv4->unicast[0].ipv4.address.in_addr,
				buf, sizeof(buf)));
	}
}

static void wifi_event_handler(struct net_mgmt_event_callback *cb, uint64_t mgmt_event,
			       struct net_if *iface)
{
	switch (mgmt_event) {
	case NET_EVENT_WIFI_CONNECT_RESULT:
		net_dhcpv4_start(net_if_get_default());
		break;
	case NET_EVENT_WIFI_DISCONNECT_RESULT:
		net_dhcpv4_stop(net_if_get_default());
		break;
	default:
		break;
	}
}

int main(void)
{
	int ret = 0;
	psa_status_t status;

	status = psa_crypto_init();
	if (status != PSA_SUCCESS) {
		LOG_ERR("PSA Crypto initialization failed: %d", status);
		return 1;
	}

	ret = tls_credential_add(CA_CERTIFICATE_TAG,
				TLS_CREDENTIAL_CA_CERTIFICATE,
				ca_certificate,
				sizeof(ca_certificate));
	if (ret < 0) {
		LOG_ERR("Failed to register public certificate: %d", ret);
		return ret;
	}

	net_mgmt_init_event_callback(&wifi_mgmt_cb, wifi_event_handler, NET_EVENT_WIFI_MASK);
	net_mgmt_add_event_callback(&wifi_mgmt_cb);
	net_mgmt_init_event_callback(&net_mgmt_cb, net_event_handler, NET_EVENT_IPV4_ADDR_ADD);
	net_mgmt_add_event_callback(&net_mgmt_cb);

	k_thread_create(&ota_thread, ota_thread_stack,
			K_THREAD_STACK_SIZEOF(ota_thread_stack),
			process_ota, NULL, NULL, NULL,
			K_PRIO_PREEMPT(5), 0, K_NO_WAIT);
	k_thread_name_set(&ota_thread, "OTA process");

	return 0;
}
