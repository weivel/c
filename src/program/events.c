#include "program.h"

#include <stdlib.h>

#include <weivel/events.h>

int program_make_bus(program_run *run) {
    weivel_standard_event_bus_options options = WEIVEL_INIT(weivel_standard_event_bus_options);
    weivel_status status;
    options.queue_capacity = run->plan.event_queue_capacity;
    options.wake = program_stop_wake_for_events;
    options.wake_context = run->options.stop;
    program_signal_lock(run->options.stop->signal);
    run->options.stop->events_waiting = 0;
    program_signal_unlock(run->options.stop->signal);
    status = weivel_standard_event_bus_create(&options, &run->bus);
    if (status != WEIVEL_STATUS_OK) {
        program_log(&run->options.log, WEIVEL_LOG_ERROR,
                    "The run ends: the event bus could not be made for a queue capacity of %u: status %u",
                    (unsigned)run->plan.event_queue_capacity, (unsigned)status);
        run->bus = NULL;
        return 0;
    }
    return 1;
}

void program_end_bus(program_run *run) {
    weivel_standard_event_bus_destroy(run->bus);
    run->bus = NULL;
}

static int declares_events(const weivel_ledger_row *row) {
    return row->events.publishes.count > 0 || row->events.subscribes.count > 0;
}

/** Forgets a plugin's events, which closes them first. */
static void forget(program_run *run, run_plugin *plugin) {
    if (plugin->events != NULL) {
        weivel_standard_event_bus_forget(run->bus, plugin->events);
        plugin->events = NULL;
    }
}

/** Offers the plugin its events. Answers 1, or 0 with `*why` the detail, the core's refusal in it when given. */
static int offers(program_run *run, run_plugin *plugin, char **why) {
    weivel_c_refusal refusal = WEIVEL_INIT(weivel_c_refusal);
    weivel_c_status status = weivel_c_host_offer_to_plugin(run->host, plugin->handle,
                                                           weivel_standard_service_events(),
                                                           (void *)plugin->events, &plugin->events_offer, &refusal);
    if (status != WEIVEL_C_STATUS_OK) {
        plugin->events_offer = NULL;
        *why = refusal.detail != NULL && refusal.detail[0] != '\0'
                   ? program_detail("its events could not be offered to it: %s", refusal.detail)
                   : program_detail("its events could not be offered to it, status %u", (unsigned)status);
    }
    weivel_c_refusal_release(&refusal);
    return status == WEIVEL_C_STATUS_OK;
}

int program_open_events(program_run *run, run_plugin *plugin, char **why) {
    weivel_ledger_row row = WEIVEL_INIT(weivel_ledger_row);
    weivel_status opened;
    *why = NULL;
    if (weivel_c_host_ledger_row(run->host, plugin->handle, &row, NULL) != WEIVEL_C_STATUS_OK) {
        *why = program_detail("its declared events could not be read");
        return 0;
    }
    if (!declares_events(&row)) {
        weivel_c_host_ledger_row_release(run->host, &row);
        return 1;
    }
    opened = weivel_standard_event_bus_open(run->bus, row.identity, &row.events, &plugin->events);
    weivel_c_host_ledger_row_release(run->host, &row);
    if (opened != WEIVEL_STATUS_OK) {
        plugin->events = NULL;
        *why = program_detail("its events could not be opened: status %u", (unsigned)opened);
        return 0;
    }
    if (!offers(run, plugin, why)) {
        forget(run, plugin);
        return 0;
    }
    return 1;
}

static void withdraw_offer(program_run *run, run_plugin *plugin) {
    weivel_c_status status;
    if (plugin->events_offer == NULL) {
        return;
    }
    status = weivel_c_plugin_offer_withdraw(plugin->events_offer, NULL);
#if defined(WEIVEL_C_TESTING)
    program_record_scope_step('e');
#endif
    if (status != WEIVEL_C_STATUS_OK) {
        program_log(&run->options.log, WEIVEL_LOG_ERROR, "The events of %s could not be withdrawn: status %u",
                    plugin->planned->manifest, (unsigned)status);
    }
    plugin->events_offer = NULL;
}

void program_close_events(program_run *run, run_plugin *plugin) {
    withdraw_offer(run, plugin);
    if (plugin->events != NULL) {
        weivel_standard_event_bus_close(run->bus, plugin->events);
    }
}

void program_forget_events(program_run *run, run_plugin *plugin) {
    withdraw_offer(run, plugin);
    forget(run, plugin);
}

void program_deliver(program_run *run) {
    weivel_status status;
    if (run->bus == NULL) {
        return;
    }
    status = weivel_standard_event_bus_deliver(run->bus);
    if (status != WEIVEL_STATUS_OK) {
        program_log(&run->options.log, WEIVEL_LOG_ERROR, "The events could not be delivered: status %u",
                    (unsigned)status);
    }
}
