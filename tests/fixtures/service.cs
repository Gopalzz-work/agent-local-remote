// A Windows service that does nothing. tests/services.test.ts compiles it with the .NET Framework.
using System.ServiceProcess;

class TestService : ServiceBase
{
    protected override void OnStart(string[] arguments) { }
    protected override void OnStop() { }
    static void Main() { Run(new TestService()); }
}
