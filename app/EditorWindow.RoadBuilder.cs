namespace ZL;

internal sealed partial class EditorWindow
{
    protected override void OnLoad(EventArgs e)
    {
        view.CoreWebView2InitializationCompleted += (_, result) =>
        {
            if (result.IsSuccess) view.CoreWebView2.AddHostObjectToScript("frsRoadBuilder", new FrsRoadBuilder());
        };
        base.OnLoad(e);
    }
}

