# frozen_string_literal: false
# cores/mkxp-z/preload/01_nxrpg_win32_ext.rb
#
# Loaded AFTER upstream `scripts/preload/win32_wrap.rb` when
# `manifest.coreOptions.mkxp.enableWin32ApiStubs == true`.
#
# Extends upstream `Win32API` (`User32` input/mouse/window stubs) with commonly
# used `Kernel32` INI helpers, `User32::GetSystemMetrics`, and `MessageBoxA/W`
# logging so Japanese/Chinese RGSS1/2/3 doujin games run without crashes.

module NxRpgWin32Ext
  module_function

  # Only report symbols constructed by numbered RGSS scripts. No argument,
  # script name, raw path or arbitrary user text is copied into the run log.
  def declaration(dll, func, location)
    return unless defined?(System) && location
    section = location.path.to_s[/\A[0-9]{1,6}(?=:)/]
    return unless section && /\A[a-z0-9_.-]{1,64}\z/.match?(dll.b) && /\A[a-zA-Z0-9_@.-]{1,64}\z/.match?(func.b)
    @declared ||= {}
    label = "#{dll}:#{func}"
    return if @declared.size >= 128 || @declared.key?(label)
    @declared[label] = true
    System.puts("[Win32API] declared #{label} at script=#{section} source=runtime")
  end

  # The upstream fallback writes @called on objects that scripts may freeze,
  # and expands the complete argument array, including large binary buffers.
  # Rate-limit outside the object and never inspect the arguments.
  def unsupported(dll, func)
    name = dll.tr('\\', '/').split('/').last.to_s.sub(/\.dll\z/i, '')
    label = [name, func].map { |part| part.b.byteslice(0, 64).gsub(/[^a-zA-Z0-9_.@-]/, '?') }.join(':')
    @reported ||= {}
    if !@reported.key?(label) && @reported.size < 64
      @reported[label] = true
      if defined?(System)
        # Runtime calls complement the static scan (computed names and archives).
        # Keep this diagnostic bounded and never serialize arguments or paths.
        location = caller_locations(2, 1).first
        section = location&.path.to_s[/\A[0-9]{1,6}(?=:)/] || '?'
        System.puts("[Win32API] unsupported #{label} at script=#{section} line=#{location&.lineno} source=runtime")
      end
    end
    Thread.current.thread_variable_set(:nxrpg_win32_error, 127) # ERROR_PROC_NOT_FOUND
    # The RGSS caller checks nonzero success for encrypt/decrypt. Other
    # exports have no verified return contract. Never synthesize a result
    # for this unavailable library, including during event initialization.
    if name.casecmp?('wfcrypt')
      win_error(193) # ERROR_BAD_EXE_FORMAT: the Windows DLL cannot run on Horizon.
      raise LoadError, "#{label} needs a Switch-compatible library (Windows DLL unavailable)"
    end
    0
  end

  # RGSS defaults to Japanese ANSI when no explicit Windows page is supplied.
  PAGES = { 0 => 'Windows-31J', 932 => 'Windows-31J', 936 => 'GBK',
            950 => 'CP950', 54936 => 'GB18030', 65001 => 'UTF-8' }.freeze

  def win_error(code)
    Thread.current.thread_variable_set(:nxrpg_win32_error, code)
    0
  end

  def write_bytes(dst, bytes)
    original = dst.encoding
    dst.replace((bytes.b + dst.byteslice(bytes.bytesize..).b).force_encoding(original))
  end

  # Ruby strings only. Numeric addresses from a Windows process are never valid here.
  def buffer_copy(dst, src, size)
    return win_error(87) unless size.is_a?(Integer) && size >= 0 && dst.is_a?(String) && !dst.frozen?
    return win_error(122) if size > dst.bytesize
    return win_error(87) unless src.nil? || (src.is_a?(String) && src.bytesize >= size)
    write_bytes(dst, src.nil? ? "\0".b * size : src.byteslice(0, size))
    0 # VOID
  end

  def uuid_bytes(text, dst, wide)
    return 87 unless dst.is_a?(String) && !dst.frozen? && dst.bytesize >= 16
    if text.nil? || text == 0
      bytes = "\0".b * 16
    else
      return 1705 unless text.is_a?(String)
      id = wide ? wide_string(text) : text.b.partition("\0").first
      return 1705 unless /\A\h{8}-\h{4}-\h{4}-\h{4}-\h{12}\z/.match?(id)
      a, b, c, d, e = id.split('-')
      bytes = [a.hex, b.hex, c.hex, d + e].pack('VvvH*')
    end
    write_bytes(dst, bytes)
    0 # RPC_S_OK
  end

  # Counts on the wide side are UTF-16 code units, including both halves of
  # surrogate pairs. Only -1 requests an implicit trailing NUL.
  def convert(to_wide, page, flags, src, count, dst, capacity, default = nil, used = nil)
    enc = PAGES[page]
    return win_error(87) unless enc && src.is_a?(String) && count.is_a?(Integer) &&
      capacity.is_a?(Integer) && capacity >= 0 && (count == -1 || count > 0)
    unicode = page == 65001 || page == 54936
    allowed = to_wide ? 8 : (unicode ? 0x80 : 0x400)
    return win_error(1004) unless flags.is_a?(Integer) && (flags & ~allowed).zero?
    default = nil if default == 0
    used = nil if used == 0
    return win_error(87) if unicode && (default || used)
    return win_error(87) if used && (!used.is_a?(String) || used.frozen? || used.bytesize < 4 || used.equal?(dst))
    return win_error(87) if default && (!default.is_a?(String) || default.empty?)
    unit = to_wide ? 1 : 2
    return win_error(87) if count * unit > src.bytesize
    input = count == -1 ? src.b : src.byteslice(0, count * unit).b
    if count == -1
      stop = input.index("\0" * unit)
      while stop && stop % unit != 0
        stop = input.index("\0\0", stop + 1)
      end
      return win_error(87) if !stop && input.bytesize.odd? && !to_wide
      input = input.byteslice(0, stop) if stop
      input << "\0" * unit
    end
    input.force_encoding(to_wide ? enc : 'UTF-16LE')
    strict = (flags & (to_wide ? 8 : 0x80)) != 0
    return win_error(1113) if strict && !input.valid_encoding?
    target = to_wide ? 'UTF-16LE' : enc
    substituted = false
    begin
      result = input.encode(target).b
    rescue Encoding::InvalidByteSequenceError, Encoding::UndefinedConversionError
      return win_error(1113) if strict
      substituted = !to_wide && !unicode
      replacement = substituted ? (default || '?').b.force_encoding(enc).each_char.first : "\uFFFD"
      result = input.encode(target, invalid: :replace, undef: :replace, replace: replacement).b
    end
    needed = result.bytesize / (to_wide ? 2 : 1)
    if capacity > 0
      return win_error(87) unless dst.is_a?(String) && !dst.frozen? && !src.equal?(dst)
      return win_error(122) if capacity < needed || dst.bytesize < result.bytesize
      write_bytes(dst, result)
    end
    write_bytes(used, [substituted ? 1 : 0].pack('V')) if used
    needed
  rescue EncodingError, ArgumentError
    win_error(1113)
  end

  # Keep complete ordinary messages and backtraces, including exceptions
  # handled inside game scripts. Bound both the work and the emitted bytes.
  def log_text(tag, value, limit = 4096)
    return unless defined?(System) && value.is_a?(String)
    text = value.byteslice(0, limit).encode('UTF-8', invalid: :replace, undef: :replace).scrub
    text = text.byteslice(0, limit).scrub('')
    text << ' [truncated]' if value.bytesize > limit
    text.gsub!(/[\x00-\x08\x0b-\x1f\x7f]/, ' ')
    text.scan(/.{1,200}/) { |line| System.puts("[RGSS] #{tag} #{line}") }
  end

  def log_exception(exception)
    return unless exception && !exception.is_a?(SystemExit)
    return if @logged_exception_id == exception.object_id
    @logged_exception_id = exception.object_id
    log_text('exception', exception.class.to_s)
    log_text('message', exception.message)
    frames = exception.backtrace || []
    frames.first(64).each_with_index { |frame, i| log_text("frame=#{i}", frame, 512) }
    log_text('frames omitted', (frames.length - 64).to_s) if frames.length > 64
  rescue StandardError
    # Do not mask a game exception if a custom exception formatter fails.
    nil
  end

  # Upstream GetClientRect recognizes handle 42 for the single RGSS surface.
  RGSS_WINDOW = 42

  def window_string(value, wide)
    return nil if value.nil? || value == 0
    return false unless value.is_a?(String)
    return wide_string(value) if wide
    text = value.b.partition("\0").first.force_encoding('UTF-8')
    text.valid_encoding? ? text : text.force_encoding(PAGES[0]).encode('UTF-8', invalid: :replace, undef: :replace)
  end

  def find_window(klass, title, wide)
    klass = window_string(klass, wide)
    title = window_string(title, wide)
    return 0 unless klass.nil? || (klass && klass.casecmp?('RGSS Player'))
    return 0 if title == false
    return RGSS_WINDOW if title.nil? || title.empty?
    titles = []
    if defined?(System)
      titles << System.game_title if System.respond_to?(:game_title)
      titles << System.window_title if System.respond_to?(:window_title)
    end
    titles.compact! # missing titles are not evidence of a mismatch
    titles.reject!(&:empty?)
    return 0 if titles.empty? && klass.nil?
    titles.empty? || titles.any? { |s| s.casecmp?(title) } ? RGSS_WINDOW : 0
  end

  def message_box(value, wide, exception)
    log_exception(exception)
    return 1 unless value.is_a?(String)
    raw = value.byteslice(0, 8192).b
    if wide
      text = wide_string(raw)
    else
      raw = raw.partition("\0").first.force_encoding('UTF-8')
      raw.force_encoding(PAGES[0]) unless raw.valid_encoding?
      text = raw.encode('UTF-8', invalid: :replace, undef: :replace)
    end
    log_text('MessageBox', text)
    1
  rescue EncodingError, ArgumentError
    1
  end

  def wide_string(value)
    return '' unless value.is_a?(String)
    bytes = value.b
    ending = (0...bytes.bytesize / 2).find { |i| bytes.getbyte(i * 2) == 0 && bytes.getbyte(i * 2 + 1) == 0 }
    bytes = bytes.byteslice(0, ending * 2) if ending
    bytes.force_encoding('UTF-16LE').encode('UTF-8', invalid: :replace, undef: :replace)
  end

  def write_buffer(buffer, value, size, wide = false)
    return 0 unless buffer.is_a?(String) && size.to_i > 0
    size = size.to_i
    if wide
      encoded = value.encode('UTF-16LE', invalid: :replace, undef: :replace).b
      out = encoded.byteslice(0, [size - 1, 0].max * 2) || ''.b
      # Avoid returning a dangling UTF-16 surrogate.
      if out.bytesize >= 2 && (0xd800..0xdbff).cover?(out.byteslice(-2, 2).unpack1('v'))
        out = out.byteslice(0, out.bytesize - 2)
      end
      payload = out + "\0\0".b
      count = out.bytesize / 2
    else
      out = value.b.byteslice(0, [size - 1, 0].max) || ''.b
      payload = out + "\0".b
      count = out.bytesize
    end
    buffer[0, payload.bytesize] = payload
    count
  end

  def read_ini_value(file_path, section, key, default_val)
    target = defined?(NxRpgSaveRedirect) ? NxRpgSaveRedirect.redirect_for_read(file_path) : file_path
    return default_val unless File.exist?(target)

    cur_sec = nil
    sec_down = section.to_s.downcase
    key_down = key.to_s.downcase
    data = File.binread(target)
    data = if data.start_with?("\xFF\xFE".b)
             data.byteslice(2..).force_encoding('UTF-16LE').encode('UTF-8', invalid: :replace, undef: :replace)
           elsif data.start_with?("\xFE\xFF".b)
             data.byteslice(2..).force_encoding('UTF-16BE').encode('UTF-8', invalid: :replace, undef: :replace)
           else
             data.sub(/\A\xEF\xBB\xBF/n, '').force_encoding('UTF-8').scrub('')
           end
    data.each_line do |raw_line|
      line = raw_line.strip
      next if line.empty? || line.start_with?(';', '#')

      if line.start_with?('[') && line.end_with?(']')
        cur_sec = line[1..-2].strip.downcase
        next
      end
      next unless cur_sec == sec_down

      eq = line.index('=')
      next unless eq

      k = line[0...eq].strip.downcase
      return line[(eq + 1)..].strip if k == key_down
    end
    default_val
  rescue StandardError
    default_val
  end

  def write_ini_value(file_path, section, key, value)
    return 0 unless defined?(NxRpgSaveRedirect) && NxRpgSaveRedirect.save_dir
    rel = NxRpgSaveRedirect.normalize_rel(file_path)
    return 0 unless rel && NxRpgSaveRedirect.save_relative_path?(rel)
    return 0 if rel.split('/').any? { |part| part == '..' }
    source = NxRpgSaveRedirect.redirect_for_read(file_path)
    target = NxRpgSaveRedirect.redirect_for_write(file_path)
    encoding = nil
    lines = if File.exist?(source)
              raw = File.binread(source)
              if raw.start_with?("\xFF\xFE".b) || raw.start_with?("\xFE\xFF".b)
                encoding = raw.start_with?("\xFF\xFE".b) ? 'UTF-16LE' : 'UTF-16BE'
                raw = raw.byteslice(2..).force_encoding(encoding).encode('UTF-8', invalid: :replace, undef: :replace)
              else
                raw = raw.force_encoding('UTF-8').scrub('')
              end
              raw.lines.map(&:chomp)
            else
              []
            end

    sec_header = "[#{section}]"
    sec_down = section.to_s.downcase
    key_down = key.to_s.downcase
    in_sec = false
    sec_end_idx = nil
    updated = false

    lines.each_with_index do |line, idx|
      stripped = line.strip
      if stripped.start_with?('[') && stripped.end_with?(']')
        if in_sec && !updated
          sec_end_idx = idx
          break
        end
        in_sec = (stripped[1..-2].strip.downcase == sec_down)
      elsif in_sec
        eq = stripped.index('=')
        if eq && stripped[0...eq].strip.downcase == key_down
          lines[idx] = "#{key}=#{value}"
          updated = true
          break
        end
      end
    end

    unless updated
      if in_sec
        insert_at = sec_end_idx || lines.length
        lines.insert(insert_at, "#{key}=#{value}")
      else
        lines << sec_header
        lines << "#{key}=#{value}"
      end
    end

    payload = lines.join("\r\n") + "\r\n"
    if encoding
      bom = encoding == 'UTF-16LE' ? "\xFF\xFE".b : "\xFE\xFF".b
      payload = bom + payload.encode(encoding).b
    end
    if defined?(NxRpgSaveRedirect)
      NxRpgSaveRedirect.ensure_dir(File.dirname(target))
      tmp = "#{target}.tmp"
      File.open(tmp, 'wb') do |file|
        file.write(payload)
        file.flush
        begin
          file.fsync
        rescue NotImplementedError, Errno::EINVAL
          nil
        end
      end
      File.rename(tmp, target)
    else
      File.binwrite(target, payload)
    end
    1
  rescue StandardError
    0
  end
end

if defined?(Win32API)
  class Win32API
    # Ruby constructors are private, including the upstream Win32 wrapper.
    if private_method_defined?(:initialize) && !private_method_defined?(:nxrpg_orig_initialize)
      alias nxrpg_orig_initialize initialize
    end
    if method_defined?(:call) && !method_defined?(:nxrpg_orig_call)
      alias nxrpg_orig_call call
    end

    def initialize(dll, func, import = 'V', export = 'V', calltype = :stdcall)
      @nxrpg_dll = dll.to_s.tr('\\', '/').split('/').last.to_s.downcase.sub(/\.dll\z/, '')
      @nxrpg_func = func.to_s.dup
      NxRpgWin32Ext.declaration(@nxrpg_dll, @nxrpg_func, caller_locations(1, 6).find { |l| l.path.to_s.match?(/\A[0-9]{1,6}:/) })
      # Upstream looks up Ruby constants, which reject decorated exports.
      if ![@nxrpg_dll, @nxrpg_func].all? { |part| /\A[a-zA-Z][a-zA-Z0-9_]*\z/.match?(part) }
        @mkxp_native_available = false
      elsif respond_to?(:nxrpg_orig_initialize, true)
        nxrpg_orig_initialize(@nxrpg_dll.dup, @nxrpg_func.dup, import, export, calltype)
      end
    end

    def call(*args)
      case [@nxrpg_dll, @nxrpg_func]
      when ['kernel32', 'RtlZeroMemory']
        return NxRpgWin32Ext.buffer_copy(args[0], nil, args[1])
      when ['kernel32', 'RtlMoveMemory']
        return NxRpgWin32Ext.buffer_copy(args[0], args[1], args[2]) if args[1].is_a?(String)
        return NxRpgWin32Ext.win_error(87)
      when ['rpcrt4', 'UuidFromString'], ['rpcrt4', 'UuidFromStringA'], ['rpcrt4', 'UuidFromStringW']
        return NxRpgWin32Ext.uuid_bytes(args[0], args[1], @nxrpg_func.end_with?('W'))
      when ['user32', 'SystemParametersInfo'], ['user32', 'SystemParametersInfoA'], ['user32', 'SystemParametersInfoW']
        if args[0] == 0x30 # SPI_GETWORKAREA, same virtual desktop as GetSystemMetrics
          dst = args[2]
          return NxRpgWin32Ext.win_error(87) unless dst.is_a?(String) && !dst.frozen? && dst.bytesize >= 16
          NxRpgWin32Ext.write_bytes(dst, [0, 0, 1280, 720].pack('V4'))
          return 1
        end
        return NxRpgWin32Ext.unsupported(@nxrpg_dll, @nxrpg_func)
      when ['kernel32', 'MultiByteToWideChar'], ['kernel32', 'WideCharToMultiByte']
        return NxRpgWin32Ext.convert(@nxrpg_func == 'MultiByteToWideChar', *args)
      when ['kernel32', 'GetPrivateProfileStringA'], ['kernel32', 'GetPrivateProfileString']
        sec, key, default_val, buf, buf_size, filename = args
        val = NxRpgWin32Ext.read_ini_value(filename.to_s, sec.to_s, key.to_s, default_val.to_s)
        return NxRpgWin32Ext.write_buffer(buf, val, buf_size)
      when ['kernel32', 'GetPrivateProfileStringW']
        sec, key, default_val, buf, buf_size, filename = args
        decode = NxRpgWin32Ext.method(:wide_string)
        val = NxRpgWin32Ext.read_ini_value(decode.call(filename), decode.call(sec), decode.call(key), decode.call(default_val))
        return NxRpgWin32Ext.write_buffer(buf, val, buf_size, true)
      when ['kernel32', 'GetPrivateProfileIntW']
        sec, key, default_int, filename = args
        decode = NxRpgWin32Ext.method(:wide_string)
        return NxRpgWin32Ext.read_ini_value(decode.call(filename), decode.call(sec), decode.call(key), default_int.to_s).to_i
      when ['kernel32', 'WritePrivateProfileStringW']
        sec, key, val, filename = args
        return 0 unless sec.is_a?(String) && key.is_a?(String) && val.is_a?(String)
        decode = NxRpgWin32Ext.method(:wide_string)
        return NxRpgWin32Ext.write_ini_value(decode.call(filename), decode.call(sec), decode.call(key), decode.call(val))
      when ['kernel32', 'GetPrivateProfileIntA'], ['kernel32', 'GetPrivateProfileInt']
        sec, key, default_int, filename = args
        val = NxRpgWin32Ext.read_ini_value(filename.to_s, sec.to_s, key.to_s, default_int.to_s)
        return val.to_i
      when ['kernel32', 'WritePrivateProfileStringA'], ['kernel32', 'WritePrivateProfileString']
        sec, key, val, filename = args
        return 0 unless sec.is_a?(String) && key.is_a?(String) && val.is_a?(String)
        return NxRpgWin32Ext.write_ini_value(filename.to_s, sec.to_s, key.to_s, val.to_s)
      when ['kernel32', 'GetFileAttributesA'], ['kernel32', 'GetFileAttributes'], ['kernel32', 'GetFileAttributesW']
        path = @nxrpg_func.end_with?('W') ? NxRpgWin32Ext.wide_string(args[0]) : args[0].to_s.split("\0", 2)[0]
        path = NxRpgSaveRedirect.redirect_for_read(path) if defined?(NxRpgSaveRedirect)
        begin
          stat = File.stat(path)
          return stat.directory? ? 0x10 : 0x80
        rescue SystemCallError, ArgumentError
          return 0xffff_ffff
        end
      when ['kernel32', 'GetLastError']
        return Thread.current.thread_variable_get(:nxrpg_win32_error) || 0
      when ['kernel32', 'SetLastError']
        Thread.current.thread_variable_set(:nxrpg_win32_error, args[0].to_i & 0xffff_ffff)
        return 0
      when ['kernel32', 'GetLocalTime'], ['kernel32', 'GetSystemTime']
        time = @nxrpg_func == 'GetSystemTime' ? Time.now.utc : Time.now
        fields = [time.year, time.month, time.wday, time.day, time.hour, time.min, time.sec, time.usec / 1000]
        args[0][0, 16] = fields.pack('v8') if args[0].is_a?(String)
        return 0
      when ['kernel32', 'GetTickCount'], ['winmm', 'timeGetTime']
        ticks = if defined?(Process::CLOCK_MONOTONIC)
                  Process.clock_gettime(Process::CLOCK_MONOTONIC, :millisecond)
                else
                  (Time.now.to_f * 1000).to_i
                end
        return ticks & 0xffff_ffff
      when ['user32', 'FindWindow'], ['user32', 'FindWindowA'], ['user32', 'FindWindowW']
        return NxRpgWin32Ext.find_window(args[0], args[1], @nxrpg_func.end_with?('W'))
      when ['user32', 'IsWindow']
        return args[0] == NxRpgWin32Ext::RGSS_WINDOW ? 1 : 0
      when ['user32', 'GetActiveWindow'], ['user32', 'GetForegroundWindow']
        return NxRpgWin32Ext::RGSS_WINDOW
      when ['user32', 'GetSystemMetrics']
        idx = args[0].to_i
        return 1280 if idx == 0 # SM_CXSCREEN
        return 720 if idx == 1  # SM_CYSCREEN
        return 0
      when ['user32', 'MessageBox'], ['user32', 'MessageBoxA'], ['user32', 'MessageBoxW']
        return NxRpgWin32Ext.message_box(args[1], @nxrpg_func.end_with?('W'), $!)
      end

      if defined?(@mkxp_native_available) && !@mkxp_native_available && !@mkxp_wrap_impl
        begin
          return NxRpgWin32Ext.unsupported(@nxrpg_dll, @nxrpg_func)
        rescue LoadError => error
          NxRpgWin32Ext.log_exception(error)
          raise
        end
      end
      return nxrpg_orig_call(*args) if respond_to?(:nxrpg_orig_call, true)
      0
    end
  end
end
