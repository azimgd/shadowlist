internal import Darwin
internal import Foundation

// Same Mach/rusage counters as packages/shadowlist-uikit/Bench/ShadowListKitBench.m.
struct BenchmarkStats {
  let cpu: Double
  let main: Double
  let footprint: Double
  static func read(thread: thread_act_t, memory: Bool) -> BenchmarkStats {
    var usage = rusage()
    getrusage(RUSAGE_SELF, &usage)
    let cpu = Double(usage.ru_utime.tv_sec + usage.ru_stime.tv_sec) +
      Double(usage.ru_utime.tv_usec + usage.ru_stime.tv_usec) / 1e6
    var info = thread_basic_info_data_t()
    var count = mach_msg_type_number_t(MemoryLayout.size(ofValue: info) / MemoryLayout<integer_t>.size)
    let status = withUnsafeMutablePointer(to: &info) { ptr in
      ptr.withMemoryRebound(to: integer_t.self, capacity: Int(count)) { thread_info(
        thread,
        thread_flavor_t(THREAD_BASIC_INFO),
        $0,
        &count
      ) }
    }
    let main = status == KERN_SUCCESS ? Double(info.user_time.seconds + info.system_time.seconds) +
      Double(info.user_time.microseconds + info.system_time.microseconds) / 1e6 : 0
    var vmInfo = task_vm_info_data_t()
    var vmCount = mach_msg_type_number_t(MemoryLayout.size(ofValue: vmInfo) / MemoryLayout<integer_t>.size)
    if memory {
      _ = withUnsafeMutablePointer(to: &vmInfo) { ptr in
        ptr.withMemoryRebound(to: integer_t.self, capacity: Int(vmCount)) { task_info(
          mach_task_self_,
          task_flavor_t(TASK_VM_INFO),
          $0,
          &vmCount
        ) }
      }
    }
    return BenchmarkStats(cpu: cpu, main: main, footprint: Double(vmInfo.phys_footprint) / 1_048_576)
  }
}
