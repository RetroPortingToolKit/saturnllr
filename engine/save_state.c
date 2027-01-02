#include "save_state.h"

#include "cd_block.h"
#include "scsp.h"
#include "scu.h"
#include "smpc.h"
#include "vdp1.h"
#include "vdp2.h"
#include "sh2_recomp/sh7604_bsc.h"
#include "sh2_recomp/sh7604_cache.h"
#include "sh2_recomp/sh7604_divu.h"
#include "sh2_recomp/sh7604_dmac.h"
#include "sh2_recomp/sh7604_frt.h"

#include <string.h>

size_t saturn_state_bytes(const SaturnStateShape *shape)
{
    size_t bytes = 0;
    for (size_t i = 0; i < shape->count; ++i) {
        const SaturnStateField *field = &shape->fields[i];
        if (field->decision == SATURN_STATE_SAVED)
            bytes += field->shape ? field->bytes / field->shape->bytes * saturn_state_bytes(field->shape) : field->bytes;
    }
    return bytes;
}

uint8_t *saturn_state_write(const SaturnStateShape *shape, const void *object, uint8_t *out)
{
    for (size_t i = 0; i < shape->count; ++i) {
        const SaturnStateField *field = &shape->fields[i];
        const uint8_t *at = (const uint8_t *)object + field->offset;
        if (field->decision != SATURN_STATE_SAVED)
            continue;
        if (!field->shape) {
            memcpy(out, at, field->bytes);
            out += field->bytes;
            continue;
        }
        for (size_t n = 0; n < field->bytes; n += field->shape->bytes)
            out = saturn_state_write(field->shape, at + n, out);
    }
    return out;
}

const uint8_t *saturn_state_read(const SaturnStateShape *shape, void *object, const uint8_t *in)
{
    for (size_t i = 0; i < shape->count; ++i) {
        const SaturnStateField *field = &shape->fields[i];
        uint8_t *at = (uint8_t *)object + field->offset;
        if (field->decision != SATURN_STATE_SAVED)
            continue;
        if (!field->shape) {
            memcpy(at, in, field->bytes);
            in += field->bytes;
            continue;
        }
        for (size_t n = 0; n < field->bytes; n += field->shape->bytes)
            in = saturn_state_read(field->shape, at + n, in);
    }
    return in;
}

void saturn_state_describe(const SaturnStateShape *shape, SaturnStateVisit visit, void *user)
{
    visit(user, shape->name, strlen(shape->name) + 1);
    for (size_t i = 0; i < shape->count; ++i) {
        const SaturnStateField *field = &shape->fields[i];
        if (field->decision != SATURN_STATE_SAVED)
            continue;
        const uint64_t bytes = field->bytes;
        visit(user, field->name, strlen(field->name) + 1);
        visit(user, &bytes, sizeof(bytes));
        if (field->shape)
            saturn_state_describe(field->shape, visit, user);
    }
}

#define T Sh2State
static const SaturnStateField sh2_fields[] = {
    SAVED(r), SAVED(pc), SAVED(pr), SAVED(sr), SAVED(gbr), SAVED(vbr), SAVED(mach), SAVED(macl), SAVED(delay_target),
    SAVED(delay_pending), SAVED(irq_inhibit), SAVED(sleeping), SAVED(cycles)
};
const SaturnStateShape saturn_state_sh2 = SATURN_STATE_SHAPE(Sh2State, sh2_fields);
#undef T

#define T Sh2Context
static const SaturnStateField sh2_context_fields[] = {
    STRUCT(state, saturn_state_sh2), KEPT(bus), KEPT(user), SAVED(interrupt_stage), SAVED(interrupt_level), SAVED(interrupt_vector),
    SAVED(mac_pc), SAVED(mac_opcode), SAVED(mac_first_operand), SAVED(byte_write_pc), SAVED(byte_write_address),
    SAVED(byte_write_opcode), SAVED(byte_write_value)
};
const SaturnStateShape saturn_state_sh2_context = SATURN_STATE_SHAPE(Sh2Context, sh2_context_fields);
#undef T

#define T Sh7604Bsc
static const SaturnStateField bsc_fields[] = {
    SAVED(bcr1), SAVED(bcr2), SAVED(wcr), SAVED(mcr), SAVED(rtcsr), SAVED(rtcnt), SAVED(rtcor), SAVED(clock_phase),
    SAVED(compare_read), SAVED(refresh_requested)
};
const SaturnStateShape saturn_state_bsc = SATURN_STATE_SHAPE(Sh7604Bsc, bsc_fields);
#undef T

#define T Sh7604System
static const SaturnStateField system_fields[] = {
    SAVED(standby_control), SAVED(cache_control), SAVED(interrupt_control), SAVED(interrupt_priority_a), SAVED(interrupt_priority_b),
    SAVED(interrupt_vectors), SAVED(serial_mode), SAVED(serial_baud), SAVED(serial_control), SAVED(serial_tx),
    SAVED(serial_multiprocessor_bit), SAVED(serial_buffered), SAVED(serial_clock), SAVED(serial_deadline), SAVED(watchdog_clocks),
    SAVED(watchdog_deadline), SAVED(watchdog_control), SAVED(watchdog_count), SAVED(watchdog_reset), SAVED(watchdog_read_flags)
};
const SaturnStateShape saturn_state_system = SATURN_STATE_SHAPE(Sh7604System, system_fields);
#undef T

#define T Sh7604CacheSet
static const SaturnStateField cache_set_fields[] = {SAVED(tag), SAVED(line), SAVED(valid), SAVED(lru)};
static const SaturnStateShape cache_set = SATURN_STATE_SHAPE(Sh7604CacheSet, cache_set_fields);
#undef T

#define T Sh7604Cache
static const SaturnStateField cache_fields[] = {STRUCT(set, cache_set)};
const SaturnStateShape saturn_state_cache = SATURN_STATE_SHAPE(Sh7604Cache, cache_fields);
#undef T

#define T Sh7604Divu
static const SaturnStateField divu_fields[] = {
    SAVED(divisor), SAVED(dividend_high), SAVED(dividend_low), SAVED(quotient), SAVED(remainder), SAVED(ready_cycle),
    SAVED(last_write_cycle), SAVED(control), SAVED(vector), SAVED(pending), SAVED(overflow), SAVED(has_written)
};
const SaturnStateShape saturn_state_divu = SATURN_STATE_SHAPE(Sh7604Divu, divu_fields);
#undef T

#define T Sh7604DmaChannel
static const SaturnStateField dma_channel_fields[] = {
    SAVED(source), SAVED(destination), SAVED(count), SAVED(read_latch), SAVED(control), SAVED(vector), SAVED(request_source),
    SAVED(end_read), SAVED(write_pending)
};
static const SaturnStateShape dma_channel = SATURN_STATE_SHAPE(Sh7604DmaChannel, dma_channel_fields);
#undef T

#define T Sh7604Dmac
static const SaturnStateField dmac_fields[] = {STRUCT(channels, dma_channel), SAVED(operation), SAVED(operation_read), SAVED(last_channel)};
const SaturnStateShape saturn_state_dmac = SATURN_STATE_SHAPE(Sh7604Dmac, dmac_fields);
#undef T

#define T Sh7604Frt
static const SaturnStateField frt_fields[] = {
    SAVED(cycles), SAVED(counter), SAVED(compare), SAVED(capture), SAVED(enable), SAVED(status), SAVED(control), SAVED(output),
    SAVED(temporary), SAVED(observed_flags)
};
const SaturnStateShape saturn_state_frt = SATURN_STATE_SHAPE(Sh7604Frt, frt_fields);
#undef T

#define T SaturnCpuStats
static const SaturnStateField cpu_stats_fields[] = {
    SAVED(fallback_episodes), SAVED(native_rebounds), SAVED(in_fallback), SAVED(interpreted_by_reason), SAVED(interpreted_by_origin),
    SAVED(native_steps), SAVED(native_work_ram_steps), SAVED(interpreted_steps), SAVED(elapsed_clocks), SAVED(interrupts),
    SAVED(hle_wait_steps)
};
const SaturnStateShape saturn_state_cpu_stats = SATURN_STATE_SHAPE(SaturnCpuStats, cpu_stats_fields);
#undef T

#define T SaturnDigitalPad
static const SaturnStateField digital_pad_fields[] = {SAVED(pressed), SAVED(connected)};
const SaturnStateShape saturn_state_digital_pad = SATURN_STATE_SHAPE(SaturnDigitalPad, digital_pad_fields);
#undef T

#define T SaturnBusFault
static const SaturnStateField bus_fault_fields[] = {SAVED(address), SAVED(value), SAVED(size), SAVED(write), SAVED(instruction)};
const SaturnStateShape saturn_state_bus_fault = SATURN_STATE_SHAPE(SaturnBusFault, bus_fault_fields);
#undef T

#define T SaturnScuDma
static const SaturnStateField scu_dma_fields[] = {
    SAVED(source), SAVED(destination), SAVED(bytes), SAVED(descriptor), SAVED(active), SAVED(final_descriptor)
};
static const SaturnStateShape scu_dma = SATURN_STATE_SHAPE(SaturnScuDma, scu_dma_fields);
#undef T

#define T SaturnScuDsp
static const SaturnStateField scu_dsp_fields[] = {
    SAVED(program), SAVED(data), SAVED(flags), SAVED(rx), SAVED(ry), SAVED(read_address), SAVED(write_address), SAVED(accumulator),
    SAVED(product), SAVED(result), SAVED(multiply), SAVED(loops), SAVED(pc), SAVED(data_port), SAVED(counters), SAVED(top),
    SAVED(delay_pc), SAVED(executed_pc), SAVED(delayed), SAVED(paused), SAVED(single_step), SAVED(end_irq), SAVED(deadline),
    SAVED(dma_deadline), SAVED(native_steps), SAVED(interpreted_steps), SAVED(dma_address), SAVED(dma_count), SAVED(dma_add),
    SAVED(dma_bank), SAVED(dma_program_index), SAVED(dma_write), SAVED(dma_hold), KEPT(catalog),
#ifdef SATURNLLR_FUNCTION_CPU
    REBUILT(bound)
#endif
};
static const SaturnStateShape scu_dsp = SATURN_STATE_SHAPE(SaturnScuDsp, scu_dsp_fields);
#undef T

#ifdef SATURNLLR_FUNCTION_CPU
#define T SaturnScuDspEvent
static const SaturnStateField scu_dsp_event_fields[] = {STRUCT(next, scu_dsp), SAVED(publish_at)};
static const SaturnStateShape scu_dsp_event = SATURN_STATE_SHAPE(SaturnScuDspEvent, scu_dsp_event_fields);
#undef T
#endif

#define T SaturnScu
static const SaturnStateField scu_fields[] = {
    SAVED(dma_config), STRUCT(dma, scu_dma), SAVED(dma_deadline), SAVED(timer_deadline), SAVED(irq_mask), SAVED(irq_pending),
    SAVED(abus_setup), SAVED(timer_compare), SAVED(timer_reload), SAVED(timer_mode), SAVED(refresh), SAVED(sdram_select),
    SAVED(dma_start_factors), STRUCT(dsp, scu_dsp),
#ifdef SATURNLLR_FUNCTION_CPU
    STRUCT(dsp_event, scu_dsp_event)
#endif
};
const SaturnStateShape saturn_state_scu = SATURN_STATE_SHAPE(SaturnScu, scu_fields);
#undef T

#define T SaturnSmpc
static const SaturnStateField smpc_fields[] = {
    SAVED(completion_clock), SAVED(rtc_clock), SAVED(pad_polls), KEPT(pad_poll), KEPT(pad_user), SAVED(pending_clocks),
    SAVED(clock_hz), SAVED(command), SAVED(pending_command), SAVED(status), SAVED(port_modes), SAVED(input), SAVED(output),
    SAVED(rtc), SAVED(memory), SAVED(setting), SAVED(pending_input), SAVED(rtc_set), SAVED(slave_on), SAVED(clock_reset_pending),
    SAVED(clock_wakeup), SAVED(busy), SAVED(reset_disabled), SAVED(want_peripherals), SAVED(peripheral_packet),
    SAVED(awaiting_continue)
};
const SaturnStateShape saturn_state_smpc = SATURN_STATE_SHAPE(SaturnSmpc, smpc_fields);
#undef T

#define T SaturnCdFilter
static const SaturnStateField cd_filter_fields[] = {
    SAVED(fad), SAVED(range), SAVED(mode), SAVED(match), SAVED(mismatch), SAVED(file), SAVED(channel), SAVED(submode),
    SAVED(submode_mask), SAVED(coding), SAVED(coding_mask)
};
static const SaturnStateShape cd_filter = SATURN_STATE_SHAPE(SaturnCdFilter, cd_filter_fields);
#undef T

#define T SaturnCdPartition
static const SaturnStateField cd_partition_fields[] = {SAVED(count), SAVED(slots)};
static const SaturnStateShape cd_partition = SATURN_STATE_SHAPE(SaturnCdPartition, cd_partition_fields);
#undef T

#define T SaturnCdSector
static const SaturnStateField cd_sector_fields[] = {
    SAVED(fad),
#ifdef SATURNLLR_DIRECT_DISC
    REBUILT(raw) /* A view of the mounted disc: saturn_cd_view_again. */
#else
    SAVED(raw)
#endif
};
static const SaturnStateShape cd_sector = SATURN_STATE_SHAPE(SaturnCdSector, cd_sector_fields);
#undef T

#define T SaturnCdTransfer
static const SaturnStateField cd_transfer_fields[] = {
    SAVED(kind), SAVED(word), SAVED(sector), SAVED(byte), SAVED(partition), SAVED(first), SAVED(count), SAVED(delete_on_finish)
};
static const SaturnStateShape cd_transfer = SATURN_STATE_SHAPE(SaturnCdTransfer, cd_transfer_fields);
#undef T

#define T SaturnDiscFileInfo
static const SaturnStateField disc_file_fields[] = {
    SAVED(fad), SAVED(size), SAVED(unit), SAVED(gap), SAVED(number), SAVED(attributes)
};
static const SaturnStateShape disc_file = SATURN_STATE_SHAPE(SaturnDiscFileInfo, disc_file_fields);
#undef T

#define T SaturnCdBlock
static const SaturnStateField cd_fields[] = {
    KEPT(source), KEPT(command_sink), KEPT(command_user), SAVED(command), SAVED(response), SAVED(interrupt), SAVED(mask),
    SAVED(command_deadline), SAVED(report_deadline), SAVED(drive_deadline), SAVED(auth_deadline), SAVED(directory_deadline),
    KEPT(profile), SAVED(fad), SAVED(play_start), SAVED(play_end), SAVED(actual_words), SAVED(data_connection),
    SAVED(last_partition), SAVED(status), SAVED(repeats), SAVED(sector_format), SAVED(put_format), SAVED(auth_type),
    SAVED(sector_remainder), SAVED(audio_head), SAVED(audio_count), SAVED(audio_byte), SAVED(clock_hz), SAVED(playing),
    SAVED(drive_fixed_speed), SAVED(initialized), SAVED(response_read), SAVED(reading_file), SAVED(directory_valid),
    SAVED(directory_more), SAVED(directory_root), SAVED(directory_count), SAVED(directory_first), SAVED(next_directory_first),
    STRUCT(directory, disc_file), STRUCT(next_directory, disc_file), STRUCT(filters, cd_filter), STRUCT(partitions, cd_partition),
    STRUCT(sectors, cd_sector), SAVED(free_slots),
#ifdef SATURNLLR_DIRECT_DISC
    REBUILT(audio), SAVED(audio_fad),
#else
    SAVED(audio),
#endif
    SAVED(free_count), STRUCT(transfer, cd_transfer)
};
const SaturnStateShape saturn_state_cd = SATURN_STATE_SHAPE(SaturnCdBlock, cd_fields);
#undef T

#define T SaturnScspTimer
static const SaturnStateField scsp_timer_fields[] = {SAVED(value), SAVED(prescaler_ticks), SAVED(running)};
static const SaturnStateShape scsp_timer = SATURN_STATE_SHAPE(SaturnScspTimer, scsp_timer_fields);
#undef T

#define T SaturnScspIrq
static const SaturnStateField scsp_irq_fields[] = {SAVED(enabled), SAVED(pending)};
static const SaturnStateShape scsp_irq = SATURN_STATE_SHAPE(SaturnScspIrq, scsp_irq_fields);
#undef T

#define T SaturnScspVoice
static const SaturnStateField scsp_voice_fields[] = {SAVED(phase), SAVED(envelope), SAVED(stage), SAVED(backwards)};
static const SaturnStateShape scsp_voice = SATURN_STATE_SHAPE(SaturnScspVoice, scsp_voice_fields);
#undef T

#define T SaturnScspLfo
static const SaturnStateField scsp_lfo_fields[] = {SAVED(sample), SAVED(phase)};
static const SaturnStateShape scsp_lfo = SATURN_STATE_SHAPE(SaturnScspLfo, scsp_lfo_fields);
#undef T

#define T SaturnScspDspState
static const SaturnStateField scsp_dsp_fields[] = {
    SAVED(counter), SAVED(input), SAVED(accumulator), SAVED(fraction), SAVED(previous_input), SAVED(address_offset),
    SAVED(transfer_address), SAVED(read_value), SAVED(write_value), SAVED(read_pending), SAVED(write_pending)
};
static const SaturnStateShape scsp_dsp = SATURN_STATE_SHAPE(SaturnScspDspState, scsp_dsp_fields);
#undef T

#define T M68kStepRegisters
static const SaturnStateField m68k_register_fields[] = {SAVED(D), SAVED(A), SAVED(SR), SAVED(PC), SAVED(USP)};
static const SaturnStateShape m68k_registers = SATURN_STATE_SHAPE(M68kStepRegisters, m68k_register_fields);
#undef T

#define T M68kStepState
static const SaturnStateField m68k_fields[] = {
    STRUCT(regs, m68k_registers), SAVED(ssp), SAVED(cycles), SAVED(instructions), SAVED(instruction_pc), SAVED(fault_address),
    SAVED(fault_opcode), SAVED(stopped), SAVED(irq_pins), SAVED(fault), SAVED(exception_vector)
};
static const SaturnStateShape m68k = SATURN_STATE_SHAPE(M68kStepState, m68k_fields);
#undef T

/* The core documents that everything besides its state lives for one instruction, or is the host's. */
#define T M68kStepContext
static const SaturnStateField m68k_context_fields[] = {
    STRUCT(state, m68k), KEPT(bus), KEPT(user), KEPT(fault_escape), KEPT(charge), KEPT(code_span), KEPT(data_region), KEPT(data_read),
    KEPT(data_write), KEPT(data_active), KEPT(owned_rmw_grants), KEPT(block_stop)
};
static const SaturnStateShape m68k_context = SATURN_STATE_SHAPE(M68kStepContext, m68k_context_fields);
#undef T

#define T SaturnScsp
static const SaturnStateField scsp_fields[] = {
    SAVED(ram), SAVED(slots), STRUCT(voices, scsp_voice),
#ifdef SATURNLLR_BLOCK_AUDIO
    SAVED(active_voices),
#endif
    STRUCT(lfos, scsp_lfo), SAVED(noise),
    SAVED(envelope_step), SAVED(envelope_gain), SAVED(total_gain), SAVED(lfo_gain), SAVED(fm_position), SAVED(fm_stack),
    SAVED(dsp_coefficients), SAVED(dsp_addresses), SAVED(dsp_program), SAVED(dsp_data), SAVED(external_audio),
    STRUCT(dsp, scsp_dsp), KEPT(dsp_catalog),
#ifdef SATURNLLR_BLOCK_AUDIO
    REBUILT(dsp_block),
#else
    REBUILT(dsp_steps),
#endif
    SAVED(dsp_miss), SAVED(dsp_touched), REBUILT(dsp_program_dirty), SAVED(control), SAVED(dsp_ring), SAVED(dma),
    SAVED(monitor_slot), SAVED(irq_level_bits), STRUCT(timers, scsp_timer), STRUCT(sound_irq, scsp_irq), STRUCT(main_irq, scsp_irq),
    SAVED(running), SAVED(result), STRUCT(cpu, m68k_context), KEPT(program), KEPT(additional_programs), KEPT(additional_program_count),
#ifdef SATURNLLR_BLOCK_AUDIO
    REBUILT(bound_code), REBUILT(bound_words), REBUILT(bound_ram_bytes),
#endif
    SAVED(last_clock), SAVED(target_cycles), SAVED(clock_fraction), SAVED(cpu_origin), SAVED(next_sample), SAVED(clock_hz),
    SAVED(samples), SAVED(audible_samples), SAVED(cpu_native_steps), SAVED(cpu_interpreted_steps), SAVED(dsp_retired_steps),
    SAVED(dsp_native_steps), SAVED(dsp_interpreted_steps), KEPT(profile), KEPT(external_source), KEPT(external_user),
    KEPT(audio_sink), KEPT(audio_user)
};
const SaturnStateShape saturn_state_scsp = SATURN_STATE_SHAPE(SaturnScsp, scsp_fields);
#undef T

#define T SaturnVdp1
static const SaturnStateField vdp1_fields[] = {
    SAVED(vram), ELSEWHERE(added),
#ifdef SATURNLLR_GPU_VIDEO
    KEPT(gpu), KEPT(gpu_user), REBUILT(vram_upload_pages), SAVED(draw_retry_pages), SAVED(wide_viewport),
    SAVED(draw_waiting_for_vram),
#else
    SAVED(framebuffer), ELSEWHERE(wide_frames), KEPT(wide_timing), SAVED(margins_hidden),
#endif
    SAVED(display_mode), SAVED(frame_control), SAVED(plot_trigger), SAVED(erase_data), SAVED(erase_upper_left),
    SAVED(erase_lower_right), SAVED(end_status), SAVED(last_command), SAVED(current_command), SAVED(draw_clock),
    SAVED(return_command), SAVED(draw_buffer), SAVED(wide_native_width), SAVED(manual_request), SAVED(erase_after_field),
    SAVED(drawing), SAVED(in_call), SAVED(wide_projected_x), SAVED(wide_sprite_edges), SAVED(local_x), SAVED(local_y),
    SAVED(system_right), SAVED(system_bottom), SAVED(user_left), SAVED(user_top), SAVED(user_right), SAVED(user_bottom),
    KEPT(profile)
};
const SaturnStateShape saturn_state_vdp1 = SATURN_STATE_SHAPE(SaturnVdp1, vdp1_fields);
#undef T

#define T SaturnVdp2
static const SaturnStateField vdp2_fields[] = {
    SAVED(vram), SAVED(cram), SAVED(tvmd), SAVED(ram_control), SAVED(external_enable), SAVED(horizontal_latch), SAVED(vertical_latch),
    SAVED(registers), SAVED(raster_deadline), SAVED(scan_clock), SAVED(line_start), SAVED(line), SAVED(line_blank_clocks),
    SAVED(hblank), SAVED(wide_clock), KEPT(profile), REBUILT(wide_hud),
#ifdef SATURNLLR_GPU_VIDEO
    REBUILT(vram_upload_pages), REBUILT(cram_upload_needed)
#endif
};
const SaturnStateShape saturn_state_vdp2 = SATURN_STATE_SHAPE(SaturnVdp2, vdp2_fields);
#undef T

#define T SaturnAddedPolygon
static const SaturnStateField added_polygon_fields[] = {SAVED(command), SAVED(shade)};
static const SaturnStateShape added_polygon = SATURN_STATE_SHAPE(SaturnAddedPolygon, added_polygon_fields);
#undef T

#define T SaturnAddedPlace
static const SaturnStateField added_place_fields[] = {SAVED(address), SAVED(first), SAVED(count), SAVED(from), SAVED(size), SAVED(bytes)};
static const SaturnStateShape added_place = SATURN_STATE_SHAPE(SaturnAddedPlace, added_place_fields);
#undef T

#define T SaturnAddedList
static const SaturnStateField added_list_fields[] = {
    STRUCT(polygons, added_polygon), STRUCT(places, added_place), SAVED(number), SAVED(place_count), SAVED(drawn)
};
static const SaturnStateShape added_list = SATURN_STATE_SHAPE(SaturnAddedList, added_list_fields);
#undef T

#define T SaturnAddedReport
static const SaturnStateField added_report_fields[] = {
    SAVED(most_polygons), SAVED(lists), SAVED(polygons), SAVED(left_out), SAVED(misplaced), SAVED(undrawn)
};
static const SaturnStateShape added_report = SATURN_STATE_SHAPE(SaturnAddedReport, added_report_fields);
#undef T

#define T SaturnAddedDrawing
static const SaturnStateField added_fields[] = {
    STRUCT(lists, added_list), SAVED(place_at), SAVED(filling), SAVED(drawing), SAVED(numbers), STRUCT(report, added_report)
};
const SaturnStateShape saturn_state_added = SATURN_STATE_SHAPE(SaturnAddedDrawing, added_fields);
#undef T
